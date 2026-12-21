#include "server/debug.hpp"
#include "server/session.hpp"
#include <algorithm>

namespace sura_server {

void Session::launch_worker(const std::shared_ptr<TurnWork> & task) {
    auto self = shared_from_this();
    worker_done_ = false;
    cancel_waiting_ = false;
    server_->active_workers.fetch_add(1, std::memory_order_relaxed);
    worker_thread_ = std::thread([self, task] { self->run_turn(task); });
}

void Session::run_turn(const std::shared_ptr<TurnWork> & task) {
    std::string pending;
    std::uint32_t sequence = 0;
    std::uint32_t segment_index = 0;
    std::vector<Outgoing> dialogue_segment;
    std::size_t dialogue_segment_bytes = 0;
    std::string failure;
    int status = 0;
    auto self = shared_from_this();
    auto flush_dialogue_segment = [&](bool announce_segment,
                                      const std::string & segment_text = std::string{}) {
        if (dialogue_segment.empty())
            return true;
        if (task->cancel.load(std::memory_order_relaxed)) {
            dialogue_segment.clear();
            dialogue_segment_bytes = 0;
            return false;
        }
        std::size_t reserved = 0;
        for (auto & frame : dialogue_segment) {
            frame.audio_bytes = frame.payload.size();
            if (!reserve_audio(frame.audio_bytes)) {
                release_audio(reserved);
                task->output_backpressure.store(true, std::memory_order_relaxed);
                dialogue_segment.clear();
                dialogue_segment_bytes = 0;
                return false;
            }
            reserved += frame.audio_bytes;
        }
        const auto first_sequence = sequence - static_cast<std::uint32_t>(dialogue_segment.size());
        const auto next_sequence = sequence;
        const auto current_segment_index = segment_index;
        if (announce_segment)
            ++segment_index;
        const auto segment_persona = task->voice->persona_id;
        const auto segment_emotion = task->voice->profile_id;
        json::object ready_event{{"type", "segment_ready"},
                                 {"turn_id", task->id},
                                 {"segment_index", current_segment_index},
                                 {"first_audio_sequence", first_sequence},
                                 {"next_audio_sequence", next_sequence},
                                 {"persona_id", segment_persona},
                                 {"emotion_id", segment_emotion},
                                 {"text", segment_text}};
        if (announce_segment && json::serialize(ready_event).size() > kMaxQueuedControlBytes) {
            release_audio(reserved);
            task->output_backpressure.store(true, std::memory_order_relaxed);
            dialogue_segment.clear();
            dialogue_segment_bytes = 0;
            return false;
        }
        auto frames = std::move(dialogue_segment);
        dialogue_segment.clear();
        dialogue_segment_bytes = 0;
        net::post(strand_, [self, task, frames = std::move(frames), announce_segment,
                            ready_event = std::move(ready_event)]() mutable {
            if (!self->connected_ || task->cancel.load(std::memory_order_relaxed)) {
                for (const auto & frame : frames)
                    self->release_audio(frame.audio_bytes);
                return;
            }
            if (announce_segment)
                self->enqueue_json(std::move(ready_event));
            for (auto & frame : frames)
                self->outgoing_.push_back(std::move(frame));
            self->write();
        });
        return true;
    };
    auto emit_audio = [self, task, &sequence, &dialogue_segment,
                       &dialogue_segment_bytes](const float *samples, int count) {
        if (task->cancel.load(std::memory_order_relaxed))
            return false;
        debug_add_audio(*self->server_, task->id, count);
        const auto pcm_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
        const auto queued_bytes = kAudioHeaderBytes + task->id.size() + pcm_bytes;
        if (task->delivery_mode == TurnWork::DeliveryMode::dialogue) {
            if (dialogue_segment_bytes + queued_bytes > kMaxDialogueSegmentBytes) {
                task->output_backpressure.store(true, std::memory_order_relaxed);
                return false;
            }
            auto frame = make_audio_frame(task->id, sequence++, samples, count);
            frame.audio_bytes = queued_bytes;
            dialogue_segment_bytes += queued_bytes;
            dialogue_segment.push_back(std::move(frame));
            return true;
        }
        if (!self->reserve_audio(queued_bytes)) {
            task->output_backpressure.store(true, std::memory_order_relaxed);
            return false;
        }
        try {
            auto frame = make_audio_frame(task->id, sequence++, samples, count);
            frame.audio_bytes = queued_bytes;
            net::post(self->strand_, [self, task, frame = std::move(frame)]() mutable {
                if (!self->connected_ || task->cancel.load(std::memory_order_relaxed)) {
                    self->release_audio(frame.audio_bytes);
                    return;
                }
                self->outgoing_.push_back(std::move(frame));
                self->write();
            });
        } catch (...) {
            self->release_audio(queued_bytes);
            throw;
        }
        return true;
    };
    auto synthesize = [&](const std::string & segment) {
        if (segment.empty() || task->cancel.load(std::memory_order_relaxed))
            return true;
        debug_set_segment(*server_, task->id, segment);
        status =
            server_->runtime.synthesize_stream(segment, task->voice->conditioning, task->voice->transcript,
                                               task->cancel, emit_audio, failure, task->seed);
        debug_set_phase(*server_, task->id, status == 0 ? "waiting_for_text" : "failed");
        if (status != 0)
            return false;
        return task->delivery_mode != TurnWork::DeliveryMode::dialogue ||
               flush_dialogue_segment(true, segment);
    };
    auto insert_silence = [&](std::uint32_t duration_ms) {
        const auto first_audio_sequence = sequence;
        std::vector<float> silence(static_cast<std::size_t>(kSilenceChunkSamples), 0.0f);
        std::uint32_t remaining_samples = duration_ms * 24;
        debug_set_phase(*server_, task->id, "inserting_silence");
        while (remaining_samples != 0) {
            if (task->cancel.load(std::memory_order_relaxed))
                return false;
            const int count = static_cast<int>(
                std::min<std::uint32_t>(remaining_samples, static_cast<std::uint32_t>(silence.size())));
            if (!emit_audio(silence.data(), count))
                return false;
            remaining_samples -= static_cast<std::uint32_t>(count);
        }
        if (task->delivery_mode == TurnWork::DeliveryMode::dialogue && !flush_dialogue_segment(false))
            return false;
        debug_set_phase(*server_, task->id, "waiting_for_text");
        auto self = shared_from_this();
        const auto next_audio_sequence = sequence;
        net::post(strand_, [self, task, first_audio_sequence, next_audio_sequence, duration_ms] {
            if (!self->connected_ || task->cancel.load(std::memory_order_relaxed))
                return;
            self->enqueue_json(json::object{{"type", "silence_inserted"},
                                            {"turn_id", task->id},
                                            {"duration_ms", duration_ms},
                                            {"first_audio_sequence", first_audio_sequence},
                                            {"next_audio_sequence", next_audio_sequence}});
        });
        return true;
    };

    for (;;) {
        TurnWork::Input input;
        bool has_input = false;
        bool ended = false;
        {
            std::unique_lock<std::mutex> lock(task->mutex);
            task->cv.wait(lock, [&] {
                return task->cancel.load(std::memory_order_relaxed) || !task->input.empty() ||
                       task->input_ended;
            });
            if (task->cancel.load(std::memory_order_relaxed))
                break;
            if (!task->input.empty()) {
                input = std::move(task->input.front());
                task->input.pop_front();
                has_input = true;
                if (input.kind == TurnWork::Input::Kind::text)
                    task->input_bytes -= input.text.size();
                else
                    task->input_control_bytes -= input.control_bytes;
            } else {
                ended = task->input_ended;
            }
        }
        if (has_input && input.kind == TurnWork::Input::Kind::profile) {
            if (!synthesize(pending))
                break;
            pending.clear();
            if (task->cancel.load(std::memory_order_relaxed))
                break;
            task->voice = input.voice;
            debug_change_profile(*server_, task->id, input.persona_id, input.emotion_id);
            auto self = shared_from_this();
            const auto next_audio_sequence = sequence;
            net::post(strand_, [self, task, input = std::move(input), next_audio_sequence]() mutable {
                if (!self->connected_ || task->cancel.load(std::memory_order_relaxed))
                    return;
                self->enqueue_json(json::object{{"type", "profile_changed"},
                                                {"turn_id", task->id},
                                                {"persona_id", input.persona_id},
                                                {"emotion_id", input.emotion_id},
                                                {"next_audio_sequence", next_audio_sequence}});
            });
            continue;
        }
        if (has_input && input.kind == TurnWork::Input::Kind::silence) {
            if (!synthesize(pending))
                break;
            pending.clear();
            if (task->cancel.load(std::memory_order_relaxed))
                break;
            if (!insert_silence(input.duration_ms))
                break;
            continue;
        }
        if (has_input)
            pending += input.text;
        if (has_input && !input.text.empty())
            debug_set_phase(*server_, task->id, "buffering_text");
        for (;;) {
            const auto lf_delimiter = pending.find("\n\n");
            const auto crlf_delimiter = pending.find("\r\n\r\n");
            const bool crlf = crlf_delimiter != std::string::npos &&
                              (lf_delimiter == std::string::npos || crlf_delimiter <= lf_delimiter);
            const auto delimiter = crlf ? crlf_delimiter : lf_delimiter;
            if (delimiter == std::string::npos)
                break;
            std::string paragraph = pending.substr(0, delimiter);
            pending.erase(0, delimiter + (crlf ? 4 : 2));
            if (!synthesize(paragraph))
                break;
        }
        if (status != 0 || task->cancel.load(std::memory_order_relaxed))
            break;
        if (ended) {
            if (!synthesize(pending))
                break;
            break;
        }
    }
    net::post(strand_, [self, task, status, failure = std::move(failure)]() mutable {
        self->worker_finished(task, status, std::move(failure));
    });
}

} // namespace sura_server

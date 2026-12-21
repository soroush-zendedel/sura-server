#include "server/debug.hpp"
#include <algorithm>

namespace sura_server {

namespace json = boost::json;

void debug_begin_turn(SharedServer & server, const std::string & turn_id, const std::string & persona_id,
                      const std::string & emotion_id, const std::string & effective_persona_id,
                      const std::string & effective_emotion_id) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    state = {};
    state.active = true;
    state.turn_id = turn_id;
    state.persona_id = persona_id;
    state.emotion_id = emotion_id;
    state.effective_persona_id = effective_persona_id;
    state.effective_emotion_id = effective_emotion_id;
    state.phase = "waiting_for_text";
    state.started_at = std::chrono::steady_clock::now();
}

void debug_add_text(SharedServer & server, const std::string & turn_id, const std::string & text) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (!state.active || state.turn_id != turn_id)
        return;
    state.turn_text_bytes += text.size();
    if (server.debug_observers == 0)
        return;
    const auto remaining = kMaxDebugTurnTextBytes - std::min(state.text.size(), kMaxDebugTurnTextBytes);
    state.text.append(text.data(), std::min(text.size(), remaining));
}

void debug_set_phase(SharedServer & server, const std::string & turn_id, const std::string & phase) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    if (server.debug_turn.turn_id == turn_id) {
        server.debug_turn.phase = phase;
        if (phase != "generating_audio")
            server.debug_turn.current_segment.clear();
    }
}

void debug_change_profile(SharedServer & server, const std::string & turn_id, const std::string & persona_id,
                          const std::string & emotion_id) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (state.turn_id != turn_id)
        return;
    state.persona_id = persona_id;
    state.emotion_id = emotion_id;
    state.effective_persona_id = persona_id;
    state.effective_emotion_id = emotion_id;
    state.phase = "waiting_for_text";
    state.current_segment.clear();
}

void debug_set_segment(SharedServer & server, const std::string & turn_id, const std::string & segment) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (state.turn_id != turn_id)
        return;
    state.phase = "generating_audio";
    if (server.debug_observers != 0)
        state.current_segment = segment;
}

void debug_add_audio(SharedServer & server, const std::string & turn_id, int sample_count) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (server.debug_observers == 0 || !state.active || state.turn_id != turn_id)
        return;
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double, std::milli>(now - state.started_at).count();
    if (!state.first_audio_ms)
        state.first_audio_ms = elapsed;
    ++state.audio_chunks;
    state.audio_samples += static_cast<std::size_t>(std::max(sample_count, 0));
    state.elapsed_ms = elapsed;
}

void debug_finish_turn(SharedServer & server, const std::string & turn_id, const std::string & phase) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (state.turn_id != turn_id)
        return;
    state.active = false;
    state.phase = phase;
    state.elapsed_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.started_at)
            .count();
    if (server.debug_observers == 0)
        state.text.clear();
    if (server.debug_observers == 0)
        state.current_segment.clear();
}

void debug_add_observer(SharedServer & server) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    if (server.debug_observers++ == 0 && server.debug_turn.active) {
        server.debug_turn.text_capture_incomplete =
            server.debug_turn.turn_text_bytes != 0 || server.debug_turn.audio_samples != 0;
        server.debug_turn.text.clear();
        server.debug_turn.current_segment.clear();
        server.debug_turn.audio_chunks = 0;
        server.debug_turn.audio_samples = 0;
        server.debug_turn.first_audio_ms.reset();
    }
}

void debug_remove_observer(SharedServer & server) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    if (server.debug_observers != 0 && --server.debug_observers == 0) {
        server.debug_turn.text.clear();
        server.debug_turn.current_segment.clear();
        server.debug_turn.audio_chunks = 0;
        server.debug_turn.audio_samples = 0;
        server.debug_turn.first_audio_ms.reset();
    }
}

json::object debug_snapshot(SharedServer & server, std::size_t & text_cursor) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    const auto begin = std::min(text_cursor, state.text.size());
    auto end = std::min(state.text.size(), begin + kMaxDebugTextDeltaBytes);
    if (end < state.text.size()) {
        while (end > begin && (static_cast<unsigned char>(state.text[end]) & 0xc0) == 0x80)
            --end;
    }
    std::string delta = state.text.substr(begin, end - begin);
    text_cursor = end;
    json::value first_audio =
        state.first_audio_ms ? json::value(*state.first_audio_ms) : json::value(nullptr);
    const double elapsed =
        state.active
            ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.started_at)
                  .count()
            : state.elapsed_ms;
    std::string segment_preview;
    if (state.current_segment.size() <= 4096)
        segment_preview = state.current_segment;
    else {
        std::size_t end = 4096;
        while (end > 0 && (static_cast<unsigned char>(state.current_segment[end]) & 0xc0) == 0x80)
            --end;
        segment_preview = state.current_segment.substr(0, end);
    }
    return json::object{{"type", "debug_status"},
                        {"active", state.active},
                        {"turn_id", state.turn_id},
                        {"persona_id", state.persona_id},
                        {"emotion_id", state.emotion_id},
                        {"effective_persona_id", state.effective_persona_id},
                        {"effective_emotion_id", state.effective_emotion_id},
                        {"phase", state.phase},
                        {"current_segment_preview", std::move(segment_preview)},
                        {"text_delta", std::move(delta)},
                        {"text_offset", text_cursor},
                        {"text_total_bytes", state.turn_text_bytes},
                        {"text_capture_incomplete", state.text_capture_incomplete},
                        {"audio_chunks", state.audio_chunks},
                        {"audio_samples", state.audio_samples},
                        {"first_audio_ms", std::move(first_audio)},
                        {"elapsed_ms", elapsed}};
}

} // namespace sura_server

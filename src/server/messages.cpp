#include "server/session.hpp"
#include "server/debug.hpp"
#include <iostream>

namespace sura_server {

json::object error_event(std::string code, std::string message, const std::string & turn_id) {
    json::object event{{"type", "error"}, {"code", std::move(code)}, {"message", std::move(message)}};
    if (!turn_id.empty()) event["turn_id"] = turn_id;
    return event;
}

void Session::handle_json(const std::string & body) {
        beast::error_code parse_ec;
        const auto value = json::parse(body, parse_ec);
        if (parse_ec || !value.is_object()) {
            enqueue_json(error_event("invalid_message", "expected a JSON object"));
            return;
        }
        const auto & object = value.as_object();
        const auto type_it = object.find("type");
        const auto id_it = object.find("turn_id");
        if (type_it == object.end() || !type_it->value().is_string() ||
            id_it == object.end() || !id_it->value().is_string()) {
            enqueue_json(error_event("invalid_message", "type and turn_id strings are required"));
            return;
        }
        const auto & json_type = type_it->value().as_string();
        const auto & json_id = id_it->value().as_string();
        const std::string type(json_type.data(), json_type.size());
        const std::string id(json_id.data(), json_id.size());
        if (type == "start") {
            if (server_->restart_pending.load(std::memory_order_relaxed)) {
                enqueue_json(error_event("restarting", "server restart is pending", id));
                return;
            }
            if (current_) {
                enqueue_json(error_event("busy", "this connection already has an active turn", id));
                return;
            }
            auto delivery_mode = TurnWork::DeliveryMode::dialogue;
            if (const auto mode = object.find("delivery_mode"); mode != object.end()) {
                if (!mode->value().is_string()) {
                    enqueue_json(error_event("invalid_message", "delivery_mode must be a string", id));
                    return;
                }
                const auto & value = mode->value().as_string();
                const std::string mode_name(value.data(), value.size());
                if (mode_name == "realtime") delivery_mode = TurnWork::DeliveryMode::realtime;
                else if (mode_name != "dialogue") {
                    enqueue_json(error_event("invalid_message",
                        "delivery_mode must be dialogue or realtime", id));
                    return;
                }
            }
            std::string persona_id = server_->default_persona_id;
            if (const auto p = object.find("persona_id"); p != object.end()) {
                if (!p->value().is_string()) {
                    enqueue_json(error_event("invalid_message", "persona_id must be a string", id));
                    return;
                }
                persona_id = std::string(p->value().as_string().data(), p->value().as_string().size());
            }
            std::string profile_id = "neutral";
            if (const auto e = object.find("emotion_id"); e != object.end()) {
                if (!e->value().is_string()) {
                    enqueue_json(error_event("invalid_message", "emotion_id must be a string", id));
                    return;
                }
                profile_id = std::string(e->value().as_string().data(), e->value().as_string().size());
            }
            std::shared_ptr<VoiceProfile> selected_profile;
            bool unknown_emotion = false;
            bool unknown_persona = false;
            bool used_fallback = false;
            {
                std::lock_guard<std::mutex> lock(server_->assets_mutex);
                unknown_emotion = server_->emotion_catalog.find(profile_id) == server_->emotion_catalog.end();
                const auto persona = server_->personas.find(persona_id);
                unknown_persona = persona == server_->personas.end();
                if (!unknown_emotion && !unknown_persona) {
                    const auto profile = persona->second.find(profile_id);
                    if (profile != persona->second.end()) selected_profile = profile->second;
                    else {
                        const auto fallback = server_->personas.find(server_->default_persona_id);
                        if (fallback != server_->personas.end()) {
                            const auto neutral = fallback->second.find("neutral");
                            if (neutral != fallback->second.end()) selected_profile = neutral->second;
                            used_fallback = true;
                        }
                    }
                }
            }
            if (unknown_emotion) {
                enqueue_json(error_event("unknown_profile", "requested emotion is not in the persona catalog", id));
                return;
            }
            if (unknown_persona) {
                enqueue_json(error_event("unknown_persona", "requested persona is not configured", id));
                return;
            }
            if (!selected_profile) {
                enqueue_json(error_event("unknown_profile", "requested profile is unavailable", id));
                return;
            }
            if (used_fallback) {
                std::cerr << "sura-server applied default neutral persona fallback\n";
            }
            const auto result = core_.start(id);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "turn could not be started", id));
                return;
            }
            current_ = std::make_shared<TurnWork>(id);
            current_->voice = std::move(selected_profile);
            current_->delivery_mode = delivery_mode;
            debug_begin_turn(*server_, id, persona_id, profile_id,
                             current_->voice->persona_id, current_->voice->profile_id);
            enqueue_json(json::object{{"type", "turn_accepted"}, {"turn_id", id},
                {"delivery_mode", delivery_mode == TurnWork::DeliveryMode::dialogue
                    ? "dialogue" : "realtime"}});
            launch_worker(current_);
            return;
        }
        if (!current_ || current_->id != id) {
            enqueue_json(error_event("unknown_turn", "turn_id is not active on this connection", id));
            return;
        }
        if (type == "text") {
            const auto text_it = object.find("text");
            if (text_it == object.end() || !text_it->value().is_string()) {
                enqueue_json(error_event("invalid_message", "text must be a string", id));
                return;
            }
            const auto & json_text = text_it->value().as_string();
            const std::string text(json_text.data(), json_text.size());
            auto task = current_;
            std::lock_guard<std::mutex> lock(task->mutex);
            if (task->input_bytes + text.size() > server_->limits.max_pending_text_bytes) {
                enqueue_json(error_event("input_backpressure", "pending text limit exceeded", id));
                return;
            }
            const auto result = core_.append_text(id, text);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "text was rejected", id));
                return;
            }
            debug_add_text(*server_, id, text);
            debug_set_phase(*server_, id, "receiving_text");
            auto accepted = core_.take_text(id);
            task->input_bytes += accepted->size();
            TurnWork::Input input;
            input.kind = TurnWork::Input::Kind::text;
            input.text = std::move(*accepted);
            task->input.push_back(std::move(input));
            task->cv.notify_one();
            return;
        }
        if (type == "profile") {
            const auto persona_it = object.find("persona_id");
            const auto emotion_it = object.find("emotion_id");
            if (persona_it == object.end() || !persona_it->value().is_string() ||
                emotion_it == object.end() || !emotion_it->value().is_string()) {
                enqueue_json(error_event("invalid_message",
                    "profile requires string persona_id and emotion_id fields", id));
                return;
            }
            const auto & persona_json = persona_it->value().as_string();
            const auto & emotion_json = emotion_it->value().as_string();
            const std::string persona_id(persona_json.data(), persona_json.size());
            const std::string emotion_id(emotion_json.data(), emotion_json.size());
            std::shared_ptr<VoiceProfile> selected_profile;
            bool unknown_persona = false;
            bool unknown_profile = false;
            {
                std::lock_guard<std::mutex> lock(server_->assets_mutex);
                const auto persona = server_->personas.find(persona_id);
                unknown_persona = persona == server_->personas.end();
                unknown_profile = server_->emotion_catalog.find(emotion_id) == server_->emotion_catalog.end();
                if (!unknown_persona && !unknown_profile) {
                    const auto profile = persona->second.find(emotion_id);
                    if (profile == persona->second.end()) unknown_profile = true;
                    else selected_profile = profile->second;
                }
            }
            if (unknown_persona) {
                enqueue_json(error_event("unknown_persona", "requested persona is not configured", id));
                return;
            }
            if (unknown_profile || !selected_profile) {
                enqueue_json(error_event("unknown_profile", "requested profile is unavailable for that persona", id));
                return;
            }
            const std::size_t control_bytes = persona_id.size() + emotion_id.size() + 32;
            auto task = current_;
            std::lock_guard<std::mutex> lock(task->mutex);
            if (task->cancel.load(std::memory_order_relaxed) || task->input_ended) {
                enqueue_json(error_event("turn_closed", "profile cannot change after turn input has closed", id));
                return;
            }
            if (control_bytes > kMaxPendingOrderedControlBytes ||
                task->input_control_bytes > kMaxPendingOrderedControlBytes - control_bytes) {
                enqueue_json(error_event("input_backpressure", "pending ordered control limit exceeded", id));
                return;
            }
            TurnWork::Input input;
            input.kind = TurnWork::Input::Kind::profile;
            input.voice = std::move(selected_profile);
            input.persona_id = persona_id;
            input.emotion_id = emotion_id;
            input.control_bytes = control_bytes;
            task->input_control_bytes += control_bytes;
            task->input.push_back(std::move(input));
            task->cv.notify_one();
            return;
        }
        if (type == "silence") {
            const auto duration_it = object.find("duration_ms");
            if (duration_it == object.end() ||
                (!duration_it->value().is_int64() && !duration_it->value().is_uint64())) {
                enqueue_json(error_event("invalid_message",
                    "silence requires an integer duration_ms field", id));
                return;
            }
            std::uint64_t duration_ms = 0;
            if (duration_it->value().is_int64()) {
                const auto signed_duration = duration_it->value().as_int64();
                if (signed_duration <= 0) {
                    enqueue_json(error_event("invalid", "duration_ms must be positive", id));
                    return;
                }
                duration_ms = static_cast<std::uint64_t>(signed_duration);
            } else {
                duration_ms = duration_it->value().as_uint64();
            }
            if (duration_ms > kMaxSilenceDurationMs) {
                enqueue_json(error_event("limit_exceeded", "duration_ms exceeds the silence limit", id));
                return;
            }
            constexpr std::size_t control_bytes = 48;
            auto task = current_;
            std::lock_guard<std::mutex> lock(task->mutex);
            if (task->cancel.load(std::memory_order_relaxed) || task->input_ended) {
                enqueue_json(error_event("turn_closed", "silence cannot be inserted after turn input has closed", id));
                return;
            }
            if (task->input_control_bytes > kMaxPendingOrderedControlBytes - control_bytes) {
                enqueue_json(error_event("input_backpressure", "pending ordered control limit exceeded", id));
                return;
            }
            TurnWork::Input input;
            input.kind = TurnWork::Input::Kind::silence;
            input.duration_ms = static_cast<std::uint32_t>(duration_ms);
            input.control_bytes = control_bytes;
            task->input_control_bytes += control_bytes;
            task->input.push_back(std::move(input));
            task->cv.notify_one();
            return;
        }
        if (type == "end") {
            const auto result = core_.end_input(id);
            if (result != CoreStatus::accepted) enqueue_json(error_event(to_string(result), "input could not be ended", id));
            else {
                debug_set_phase(*server_, id, "input_ended");
                auto task = current_;
                std::lock_guard<std::mutex> lock(task->mutex);
                task->input_ended = true;
                task->cv.notify_one();
            }
            return;
        }
        if (type == "cancel") {
            const auto result = core_.request_cancel(id);
            if (result != CoreStatus::accepted) {
                enqueue_json(error_event(to_string(result), "turn could not be cancelled", id));
                return;
            }
            auto task = current_;
            debug_set_phase(*server_, id, "cancelling");
            task->cancel.store(true, std::memory_order_relaxed);
            {
                std::lock_guard<std::mutex> lock(task->mutex);
                task->input.clear();
                task->input_bytes = 0;
                task->input_control_bytes = 0;
                task->cv.notify_one();
            }
            cancel_waiting_ = true;
            maybe_finish_cancel();
            return;
        }
        enqueue_json(error_event("unknown_type", "supported types are start, text, profile, silence, end, cancel", id));
    }

} // namespace sura_server

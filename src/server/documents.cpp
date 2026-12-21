#include "server/documents.hpp"
#include <filesystem>

namespace sura_server {

namespace json = boost::json;

json::object catalog_document(const SharedServer & server) {
    std::lock_guard<std::mutex> lock(server.assets_mutex);
    json::array emotions;
    for (const auto & emotion : server.emotion_catalog) emotions.emplace_back(emotion);
    json::array personas;
    for (const auto & persona : server.personas) {
        json::array profiles;
        for (const auto & profile : persona.second) profiles.emplace_back(profile.first);
        personas.emplace_back(json::object{{"persona_id", persona.first},
                                           {"emotion_ids", std::move(profiles)}});
    }
    return json::object{{"type", "catalog"}, {"protocol_version", 1},
                        {"ready", server.ready}, {"default_persona_id", server.default_persona_id},
                        {"personas_directory", server.personas_directory},
                        {"emotion_ids", std::move(emotions)}, {"personas", std::move(personas)},
                        {"missing_profile_fallback", json::object{{"persona_id", server.default_persona_id},
                                                                  {"emotion_id", "neutral"}}}};
}

json::object info_document(const SharedServer & server) {
    auto thread_setting = [](int count) -> json::object {
        return count == 0 ? json::object{{"mode", "automatic"}}
                          : json::object{{"mode", "explicit"}, {"count", count}};
    };
    json::object endpoints;
    endpoints["discovery"] = json::object{{"method", "GET"}, {"path", "/"}};
    endpoints["info"] = json::object{{"method", "GET"}, {"path", "/v1/info"}};
    endpoints["catalog"] = json::object{{"method", "GET"}, {"path", "/v1/catalog"}};
    endpoints["models"] = json::object{{"method", "GET"}, {"path", "/v1/models"}};
    endpoints["liveness"] = json::object{{"method", "GET"}, {"path", "/health/live"}};
    endpoints["readiness"] = json::object{{"method", "GET"}, {"path", "/health/ready"}};
    endpoints["cache_status"] = json::object{{"method", "GET"}, {"path", "/v1/cache/status"}};
    endpoints["cache_refresh"] = json::object{{"method", "POST"}, {"path", "/v1/cache/refresh"}};
    endpoints["restart"] = json::object{{"method", "POST"}, {"path", "/v1/admin/restart"},
        {"authentication", "Bearer"}};
    endpoints["debug_stream"] = json::object{{"transport", "websocket"}, {"path", "/v1/debug"},
                                             {"subprotocol", kDebugSubprotocol}};
    endpoints["synthesis"] = json::object{{"transport", "websocket"}, {"path", "/v1/tts"},
                                           {"subprotocol", kSubprotocol}};
    json::object status{{"state", server.ready ? "ready" : "not_ready"},
                        {"active_connections", server.connections.load(std::memory_order_relaxed)},
                        {"maximum_connections", kMaxConnections},
                        {"active_inference_turns", server.active_workers.load(std::memory_order_relaxed)},
                        {"maximum_inference_turns", 1}};
    json::object limits{{"max_control_message_bytes", kMaxMessageBytes},
                        {"max_turn_id_bytes", server.limits.max_turn_id_bytes},
                        {"max_text_chunk_bytes", server.limits.max_text_chunk_bytes},
                        {"max_pending_text_bytes", server.limits.max_pending_text_bytes},
                        {"max_turn_text_bytes", server.limits.max_turn_text_bytes},
                        {"max_turns_per_connection", server.limits.max_turns_per_session},
                        {"max_queued_audio_bytes_per_connection", server.max_queued_audio_bytes},
                        {"max_dialogue_segment_audio_bytes", kMaxDialogueSegmentBytes},
                        {"websocket_idle_timeout_seconds", server.websocket_idle_timeout_seconds}};
    json::object turn_options{{"controls", json::array{"start", "text", "profile", "silence", "end", "cancel"}},
                              {"start_fields", json::array{"turn_id", "persona_id", "emotion_id", "delivery_mode"}},
                              {"profile_fields", json::array{"turn_id", "persona_id", "emotion_id"}},
                              {"silence_fields", json::array{"turn_id", "duration_ms"}},
                              {"max_silence_duration_ms", kMaxSilenceDurationMs},
                              {"max_pending_ordered_control_bytes", kMaxPendingOrderedControlBytes},
                              {"response_events", json::array{"profile_changed", "silence_inserted", "segment_ready"}},
                              {"segment_ready_fields", json::array{"segment_index", "first_audio_sequence",
                                  "next_audio_sequence", "persona_id", "emotion_id", "text"}},
                              {"delivery_modes", json::array{"dialogue", "realtime"}},
                              {"default_delivery_mode", "dialogue"},
                              {"missing_profile_fallback", "default_persona_neutral"}};
    json::object capabilities{{"streaming_audio", true}, {"persona_selection", true},
                              {"emotion_profile_selection", true}, {"cooperative_cancellation", true},
                              {"native_operation_interruptible", false}, {"cache_refresh", true},
                              {"live_debug_stream", true}, {"mid_turn_profile_switching", true}};
    json::object runtime{{"backend", server.backend}, {"engine_version", server.runtime.version()},
                         {"reference_conditioning", server.reference_conditioning},
                         {"execution_mode", server.execution_mode},
                         {"blas_vendor", SURA_SERVER_BLAS_VENDOR},
                         {"available_backends", SURA_SERVER_HAS_BLAS
                            ? json::array{"cpu", "blas"} : json::array{"cpu"}},
                         {"talker_threads", thread_setting(server.talker_threads)},
                         {"codec_threads", thread_setting(server.codec_threads)},
                         {"stream_frames", server.stream_frames == 0
                             ? json::value("engine_default") : json::value(server.stream_frames)}};
    json::object audio{{"sample_rate", 24000}, {"channels", 1}, {"encoding", "s16le"},
                       {"framing", "SURA"}, {"framing_version", 1}};
    json::object asset_paths{{"models_search_directory", server.models_search_directory},
                             {"talker_model_directory", std::filesystem::path(server.talker_path).parent_path().string()},
                             {"codec_model_directory", std::filesystem::path(server.codec_path).parent_path().string()},
                             {"cache_directory", server.cache_dir},
                             {"personas_directory", server.personas_directory},
                             {"talker_model", server.talker_path}, {"codec_model", server.codec_path}};
    json::object refresh_status;
    {
        std::lock_guard<std::mutex> lock(server.cache_status_mutex);
        refresh_status = json::object{{"job_id", server.cache_refresh_job_id},
                                      {"state", server.cache_refresh_state},
                                      {"completed_profiles", server.cache_refresh_completed},
                                      {"total_profiles", server.cache_refresh_total}};
    }
    return json::object{{"service", "sura-server"}, {"protocol_version", 1},
                        {"status", std::move(status)}, {"endpoints", std::move(endpoints)},
                        {"audio", std::move(audio)}, {"limits", std::move(limits)},
                        {"turn_options", std::move(turn_options)},
        {"capabilities", std::move(capabilities)}, {"runtime", std::move(runtime)},
                        {"asset_paths", std::move(asset_paths)},
                        {"defaults", json::object{{"persona_id", server.default_persona_id},
                                                  {"emotion_id", "neutral"}}},
                        {"cache_refresh", std::move(refresh_status)},
                        {"cache_refresh_supported", true}, {"authentication", json::object{
                            {"scheme", "Bearer"}, {"configured", !server.api_key.empty()},
                            {"protected_endpoints", json::array{"POST /v1/cache/refresh",
                                "POST /v1/admin/restart", "PUT /v1/settings"}}}},
                        {"catalog_path", "/v1/catalog"}};
}

json::object discovery_document(const SharedServer & server) {
    return json::object{{"type", "api_index"}, {"service", "sura-server"},
                        {"protocol_version", 1},
                        {"status", server.ready ? "ready" : "not_ready"},
                        {"description", "CPU Qwen text-to-speech service API"},
                        {"endpoints", json::object{
                            {"self", "/"}, {"info", "/v1/info"}, {"catalog", "/v1/catalog"},
                            {"models", "/v1/models"}, {"liveness", "/health/live"},
                            {"readiness", "/health/ready"},
                            {"cache_status", "/v1/cache/status"},
                            {"cache_refresh", json::object{{"method", "POST"}, {"path", "/v1/cache/refresh"}}},
                            {"restart", json::object{{"method", "POST"}, {"path", "/v1/admin/restart"},
                                {"authentication", "Bearer"}}},
                            {"settings", json::object{{"methods", json::array{"GET", "PUT"}},
                                {"path", "/v1/settings"}}},
                            {"debug_stream", json::object{{"transport", "websocket"},
                                                          {"path", "/v1/debug"},
                                                          {"subprotocol", kDebugSubprotocol}}},
                            {"synthesis", json::object{{"transport", "websocket"},
                                                       {"path", "/v1/tts"},
                                                       {"subprotocol", kSubprotocol}}}}}};
}

json::object models_document(const SharedServer & server) {
    return json::object{{"type", "models"}, {"ready", server.ready},
                        {"family", "Qwen3-TTS"}, {"variant", "Base"},
                        {"backend", server.backend}, {"engine_version", server.runtime.version()},
                        {"assets", json::object{{"models_search_directory", server.models_search_directory},
                                                {"talker_model_directory", std::filesystem::path(server.talker_path).parent_path().string()},
                                                {"codec_model_directory", std::filesystem::path(server.codec_path).parent_path().string()},
                                                {"talker", server.talker_path},
                                                {"codec", server.codec_path}}}};
}

json::object cache_status_document(const SharedServer & server) {
    std::lock_guard<std::mutex> lock(server.cache_status_mutex);
    return json::object{{"type", "cache_status"}, {"job_id", server.cache_refresh_job_id},
                        {"state", server.cache_refresh_state},
                        {"completed_profiles", server.cache_refresh_completed},
                        {"total_profiles", server.cache_refresh_total},
                        {"error_code", server.cache_refresh_error}};
}

} // namespace sura_server

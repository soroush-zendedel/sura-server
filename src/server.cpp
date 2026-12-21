// Implements the local HTTP/WebSocket service, persona discovery/cache, and ordered synthesis turns.
#include "sura-server/protocol_core.hpp"
#include "sura-server/runtime.hpp"
#include "sha256.hpp"

#include <boost/asio.hpp>
#include <boost/asio/strand.hpp>
#include <boost/beast.hpp>
#include <boost/json.hpp>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <condition_variable>
#include <csignal>
#include <chrono>
#include <cctype>
#include <cstdlib>
#include <cstdlib>
#include <deque>
#include <filesystem>
#include <fstream>
#include <cstdio>
#include <iostream>
#include <iomanip>
#include <iterator>
#include <limits>
#include <memory>
#include <map>
#include <mutex>
#include <optional>
#include <random>
#include <stdexcept>
#include <string>
#include <sstream>
#include <set>
#include <sys/stat.h>
#include <unistd.h>
#include <thread>
#include <vector>

namespace net = boost::asio;
namespace beast = boost::beast;
namespace websocket = beast::websocket;
namespace http = beast::http;
namespace json = boost::json;
using tcp = net::ip::tcp;

namespace sura_server {
namespace {

constexpr std::size_t kMaxConnections = 32;
constexpr std::size_t kMaxMessageBytes = 64 * 1024;
constexpr std::size_t kDefaultMaxQueuedAudioBytes = 1024 * 1024;
constexpr std::size_t kMaxDialogueSegmentBytes = 1024 * 1024;
constexpr std::size_t kMaxQueuedControlBytes = 64 * 1024;
constexpr std::size_t kMaxDebugTurnTextBytes = 1024 * 1024;
constexpr std::size_t kMaxDebugTextDeltaBytes = 4096;
constexpr std::size_t kMaxPendingOrderedControlBytes = 64 * 1024;
constexpr std::uint32_t kMaxSilenceDurationMs = 60'000;
constexpr int kSilenceChunkSamples = 2400; // 100 ms at 24 kHz mono.
constexpr int kSocketSendBufferBytes = 16 * 1024;
constexpr char kSubprotocol[] = "sura.tts.v1";
constexpr char kDebugSubprotocol[] = "sura.debug.v1";
volatile std::sig_atomic_t stop_requested = 0;
std::atomic<bool> restart_requested{false};
std::mutex restart_args_mutex;
std::vector<std::string> restart_args;

void request_stop(int) { stop_requested = 1; }

bool authorized_request(const http::request<http::string_body> & request,
                       const std::string & api_key) {
    if (api_key.empty()) return false;
    const auto value = request[http::field::authorization];
    const std::string expected = "Bearer " + api_key;
    if (value.size() != expected.size()) return false;
    unsigned char difference = 0;
    for (std::size_t i = 0; i < expected.size(); ++i)
        difference |= static_cast<unsigned char>(value[i] ^ expected[i]);
    return difference == 0;
}

void persist_runtime_settings(const std::map<std::string, std::string> & updates) {
    std::ifstream input(".env");
    std::vector<std::string> lines;
    std::set<std::string> written;
    std::string line;
    while (std::getline(input, line)) {
        const auto equals = line.find('=');
        if (equals != std::string::npos) {
            const auto key = line.substr(0, equals);
            const auto found = updates.find(key);
            if (found != updates.end()) {
                lines.push_back(key + "=" + found->second);
                written.insert(key);
                continue;
            }
        }
        lines.push_back(line);
    }
    for (const auto & [key, value] : updates)
        if (!written.count(key)) lines.push_back(key + "=" + value);
    const std::string temporary = ".env.restart-tmp";
    {
        std::ofstream output(temporary, std::ios::trunc);
        if (!output) throw std::runtime_error("cannot create temporary .env file");
        for (const auto & entry : lines) output << entry << '\n';
        output.flush();
        if (!output) throw std::runtime_error("cannot write temporary .env file");
    }
    ::chmod(temporary.c_str(), 0600);
    if (std::rename(temporary.c_str(), ".env") != 0) {
        std::remove(temporary.c_str());
        throw std::runtime_error("cannot atomically replace .env");
    }
    for (const auto & [key, value] : updates)
        if (setenv(key.c_str(), value.c_str(), 1) != 0)
            throw std::runtime_error("cannot update process environment");
}

struct ServerConfig {
    std::string talker;
    std::string codec;
    std::string reference_wav;
    std::string models_dir = "/app/models";
    std::string personas_dir = "/app/personas";
    std::string cache_dir = "cache/conditioning";
    std::string persona_id = "default";
    std::string bind_address = "127.0.0.1";
    unsigned short port = 1129;
    RuntimeConfig runtime;
    int cpu_threads = 0;
    int codec_threads = 0;
    int stream_frames = 0;
    std::size_t max_queued_audio_bytes = kDefaultMaxQueuedAudioBytes;
    unsigned websocket_idle_timeout_seconds = 300;
    std::string api_key;
    std::string execution_mode = "overlap";
    std::string listen_host = "127.0.0.1";
    unsigned listen_port = 1129;
};

bool resolve_default_model_pair(ServerConfig & config) {
    const std::string talker_name = "qwen-talker-0.6b-base-Q4_K_M.gguf";
    const std::string codec_name = "qwen-tokenizer-12hz-Q4_K_M.gguf";
    std::vector<std::filesystem::path> roots{config.models_dir};
    if (config.models_dir == "/app/models") {
        roots.emplace_back("models");
        roots.emplace_back("../../models");
    }
    for (const auto & root : roots) {
        const std::vector<std::filesystem::path> dirs{root, root / "Qwen3-TTS-0.6B-GGUF"};
        for (const auto & dir : dirs) {
            const auto talker = dir / talker_name;
            const auto codec = dir / codec_name;
            std::error_code ec;
            if (std::filesystem::is_regular_file(talker, ec) && !ec &&
                std::filesystem::is_regular_file(codec, ec) && !ec) {
                config.talker = talker.string();
                config.codec = codec.string();
                std::cerr << "sura-server selected a compatible local model pair\n";
                return true;
            }
        }
    }
    return false;
}

struct SharedServer {
    NativeRuntime runtime;
    struct VoiceProfile {
        std::string wav_path;
        std::string persona_id;
        std::string profile_id;
        std::vector<float> audio;
        std::string transcript;
        VoiceConditioning conditioning;
    };
    std::map<std::string, std::map<std::string, std::shared_ptr<VoiceProfile>>> personas;
    std::set<std::string> emotion_catalog;
    mutable std::mutex assets_mutex;
    std::string default_persona_id = "default";
    std::string models_search_directory;
    std::string personas_directory;
    std::string talker_path;
    std::string codec_path;
    std::string reference_wav_override;
    std::string cache_dir = "cache/conditioning";
    std::string startup_error;
    bool ready = false;
    std::string backend = "cpu";
    std::string reference_conditioning = "speaker_only";
    int talker_threads = 0;
    int codec_threads = 0;
    int stream_frames = 0;
    std::size_t max_queued_audio_bytes = kDefaultMaxQueuedAudioBytes;
    unsigned websocket_idle_timeout_seconds = 300;
    std::string api_key;
    std::string execution_mode = "overlap";
    std::string listen_host = "127.0.0.1";
    unsigned listen_port = 1129;
    CoreLimits limits;
    std::shared_ptr<InferenceAdmission> admission = std::make_shared<InferenceAdmission>();
    std::atomic<std::size_t> connections{0};
    std::atomic<std::size_t> active_workers{0};
    std::atomic<bool> cache_refreshing{false};
    std::atomic<bool> restart_pending{false};
    mutable std::mutex cache_status_mutex;
    std::string cache_refresh_state = "idle";
    std::string cache_refresh_job_id;
    std::string cache_refresh_error;
    std::size_t cache_refresh_total = 0;
    std::size_t cache_refresh_completed = 0;
    std::uint64_t cache_refresh_sequence = 0;
    std::thread cache_refresh_thread;
    struct DebugTurn {
        bool active = false;
        bool text_capture_incomplete = false;
        std::string turn_id;
        std::string persona_id;
        std::string emotion_id;
        std::string effective_persona_id;
        std::string effective_emotion_id;
        std::string phase = "idle";
        std::string text;
        std::string current_segment;
        std::size_t audio_chunks = 0;
        std::size_t audio_samples = 0;
        std::size_t turn_text_bytes = 0;
        std::optional<double> first_audio_ms;
        std::chrono::steady_clock::time_point started_at{};
        double elapsed_ms = 0;
    } debug_turn;
    mutable std::mutex debug_mutex;
    std::size_t debug_observers = 0;

    ~SharedServer() {
        if (cache_refresh_thread.joinable()) cache_refresh_thread.join();
    }
};

void debug_begin_turn(SharedServer & server, const std::string & turn_id,
                      const std::string & persona_id, const std::string & emotion_id,
                      const std::string & effective_persona_id,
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
    if (!state.active || state.turn_id != turn_id) return;
    state.turn_text_bytes += text.size();
    if (server.debug_observers == 0) return;
    const auto remaining = kMaxDebugTurnTextBytes - std::min(state.text.size(), kMaxDebugTurnTextBytes);
    state.text.append(text.data(), std::min(text.size(), remaining));
}

void debug_set_phase(SharedServer & server, const std::string & turn_id, const std::string & phase) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    if (server.debug_turn.turn_id == turn_id) {
        server.debug_turn.phase = phase;
        if (phase != "generating_audio") server.debug_turn.current_segment.clear();
    }
}

void debug_change_profile(SharedServer & server, const std::string & turn_id,
                          const std::string & persona_id, const std::string & emotion_id) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (state.turn_id != turn_id) return;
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
    if (state.turn_id != turn_id) return;
    state.phase = "generating_audio";
    if (server.debug_observers != 0) state.current_segment = segment;
}

void debug_add_audio(SharedServer & server, const std::string & turn_id, int sample_count) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (server.debug_observers == 0 || !state.active || state.turn_id != turn_id) return;
    const auto now = std::chrono::steady_clock::now();
    const double elapsed = std::chrono::duration<double, std::milli>(now - state.started_at).count();
    if (!state.first_audio_ms) state.first_audio_ms = elapsed;
    ++state.audio_chunks;
    state.audio_samples += static_cast<std::size_t>(std::max(sample_count, 0));
    state.elapsed_ms = elapsed;
}

void debug_finish_turn(SharedServer & server, const std::string & turn_id, const std::string & phase) {
    std::lock_guard<std::mutex> lock(server.debug_mutex);
    auto & state = server.debug_turn;
    if (state.turn_id != turn_id) return;
    state.active = false;
    state.phase = phase;
    state.elapsed_ms = std::chrono::duration<double, std::milli>(
        std::chrono::steady_clock::now() - state.started_at).count();
    if (server.debug_observers == 0) state.text.clear();
    if (server.debug_observers == 0) state.current_segment.clear();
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
        while (end > begin && (static_cast<unsigned char>(state.text[end]) & 0xc0) == 0x80) --end;
    }
    std::string delta = state.text.substr(begin, end - begin);
    text_cursor = end;
    json::value first_audio = state.first_audio_ms ? json::value(*state.first_audio_ms) : json::value(nullptr);
    const double elapsed = state.active
        ? std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - state.started_at).count()
        : state.elapsed_ms;
    std::string segment_preview;
    if (state.current_segment.size() <= 4096) segment_preview = state.current_segment;
    else {
        std::size_t end = 4096;
        while (end > 0 && (static_cast<unsigned char>(state.current_segment[end]) & 0xc0) == 0x80) --end;
        segment_preview = state.current_segment.substr(0, end);
    }
    return json::object{{"type", "debug_status"}, {"active", state.active},
                        {"turn_id", state.turn_id}, {"persona_id", state.persona_id},
                        {"emotion_id", state.emotion_id},
                        {"effective_persona_id", state.effective_persona_id},
                        {"effective_emotion_id", state.effective_emotion_id},
                        {"phase", state.phase}, {"current_segment_preview", std::move(segment_preview)},
                        {"text_delta", std::move(delta)}, {"text_offset", text_cursor},
                        {"text_total_bytes", state.turn_text_bytes},
                        {"text_capture_incomplete", state.text_capture_incomplete},
                        {"audio_chunks", state.audio_chunks}, {"audio_samples", state.audio_samples},
                        {"first_audio_ms", std::move(first_audio)}, {"elapsed_ms", elapsed}};
}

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

struct TurnWork {
    enum class DeliveryMode { dialogue, realtime };
    struct Input {
        enum class Kind { text, profile, silence } kind = Kind::text;
        std::string text;
        std::shared_ptr<const SharedServer::VoiceProfile> voice;
        std::string persona_id;
        std::string emotion_id;
        std::uint32_t duration_ms = 0;
        std::size_t control_bytes = 0;
    };
    explicit TurnWork(std::string value) : id(std::move(value)) {}
    std::string id;
    DeliveryMode delivery_mode = DeliveryMode::dialogue;
    std::shared_ptr<const SharedServer::VoiceProfile> voice;
    std::mutex mutex;
    std::condition_variable cv;
    std::deque<Input> input;
    std::size_t input_bytes = 0;
    std::size_t input_control_bytes = 0;
    bool input_ended = false;
    std::atomic<bool> cancel{false};
    std::atomic<bool> output_backpressure{false};
};

std::string read_transcript(const std::filesystem::path & path) {
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) return {};
    const auto size = std::filesystem::file_size(path, ec);
    if (ec || size > 16 * 1024) throw std::runtime_error("persona transcript exceeds 16 KiB");
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read persona transcript");
    return std::string(std::istreambuf_iterator<char>(file), {});
}

std::set<std::string> read_emotion_catalog(const std::filesystem::path & path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("persona catalog is unavailable");
    const std::string data(std::istreambuf_iterator<char>(file), {});
    const auto parsed = boost::json::parse(data);
    if (!parsed.is_object()) throw std::runtime_error("persona catalog must be a JSON object");
    const auto & object = parsed.as_object();
    const auto emotions_it = object.find("emotion_ids");
    if (emotions_it == object.end() || !emotions_it->value().is_array())
        throw std::runtime_error("persona catalog is missing emotion_ids");
    std::set<std::string> emotions;
    for (const auto & item : emotions_it->value().as_array()) {
        if (!item.is_string() || item.as_string().empty() ||
            !emotions.emplace(item.as_string().c_str()).second)
            throw std::runtime_error("persona catalog has invalid emotion_ids");
    }
    if (emotions.find("neutral") == emotions.end())
        throw std::runtime_error("persona catalog must include neutral");
    return emotions;
}

std::map<std::string, std::string> read_reference_texts(const std::filesystem::path & path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return {};
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot read persona reference_texts.json");
    const std::string data(std::istreambuf_iterator<char>(file), {});
    const auto parsed = boost::json::parse(data);
    if (!parsed.is_object()) throw std::runtime_error("reference_texts.json must be a JSON object");
    std::map<std::string, std::string> result;
    for (const auto & item : parsed.as_object()) {
        if (!item.value().is_string())
            throw std::runtime_error("reference_texts.json values must be strings");
        const auto text = item.value().as_string();
        if (text.size() > 16 * 1024)
            throw std::runtime_error("persona transcript exceeds 16 KiB");
        result.emplace(item.key_c_str(), std::string(text.data(), text.size()));
    }
    return result;
}

std::string profile_transcript(const std::filesystem::path & wav,
                               const std::map<std::string, std::string> & manifest) {
    const auto id = wav.stem().string();
    const auto found = manifest.find(id);
    if (found != manifest.end()) return found->second;
    auto text_path = wav;
    text_path.replace_extension(".txt");
    return read_transcript(text_path);
}

struct FileSignature { std::string path; std::uintmax_t size; std::int64_t mtime_ns; };

FileSignature file_signature(const std::filesystem::path & source) {
    const auto path = std::filesystem::canonical(source);
    struct stat st{};
    if (::stat(path.c_str(), &st) != 0) throw std::runtime_error("cannot stat asset for cache key");
    return {path.string(), static_cast<std::uintmax_t>(st.st_size),
            static_cast<std::int64_t>(st.st_mtim.tv_sec) * 1000000000LL + st.st_mtim.tv_nsec};
}

std::string python_json_string(const std::string & input) {
    std::ostringstream out;
    out << '"';
    for (std::size_t i = 0; i < input.size();) {
        const auto c = static_cast<unsigned char>(input[i]);
        if (c == '"' || c == '\\') { out << '\\' << static_cast<char>(c); ++i; }
        else if (c < 0x20) {
            static constexpr char hex[] = "0123456789abcdef";
            out << "\\u00" << hex[c >> 4] << hex[c & 15]; ++i;
        } else if (c < 0x80) { out << static_cast<char>(c); ++i; }
        else {
            std::uint32_t cp = c & (c < 0xe0 ? 0x1f : c < 0xf0 ? 0x0f : 0x07);
            const std::size_t count = c < 0xe0 ? 2 : c < 0xf0 ? 3 : 4;
            if (i + count > input.size()) throw std::runtime_error("invalid UTF-8 path");
            for (std::size_t j = 1; j < count; ++j)
                cp = (cp << 6) | (static_cast<unsigned char>(input[i+j]) & 0x3f);
            auto emit16 = [&out](std::uint16_t x) {
                static constexpr char h[] = "0123456789abcdef";
                out << "\\u" << h[(x >> 12) & 15] << h[(x >> 8) & 15]
                    << h[(x >> 4) & 15] << h[x & 15];
            };
            if (cp <= 0xffff) emit16(static_cast<std::uint16_t>(cp));
            else { cp -= 0x10000; emit16(static_cast<std::uint16_t>(0xd800 + (cp >> 10)));
                   emit16(static_cast<std::uint16_t>(0xdc00 + (cp & 0x3ff))); }
            i += count;
        }
    }
    out << '"';
    return out.str();
}

std::string signature_json(const FileSignature & s) {
    return "{\"mtime_ns\":" + std::to_string(s.mtime_ns) + ",\"path\":" +
           python_json_string(s.path) + ",\"size\":" + std::to_string(s.size) + "}";
}

std::string sha256_file(const std::filesystem::path & path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot read asset for cache key");
    std::vector<std::uint8_t> bytes((std::istreambuf_iterator<char>(in)), {});
    return detail::sha256(bytes.data(), bytes.size());
}

std::string conditioning_key(const std::string & profile_path, const std::string & talker,
                            const std::string & codec, const std::string & runtime_version,
                            int num_codebooks) {
    const auto profile = file_signature(profile_path);
    const auto talker_sig = file_signature(talker);
    const auto codec_sig = file_signature(codec);
    const auto audio_hash = sha256_file(profile.path);
    const std::string identity = "{\"audio_sha256\":" + python_json_string(audio_hash) +
        ",\"cache_version\":1,\"codec\":" + signature_json(codec_sig) +
        ",\"num_codebooks\":" + std::to_string(num_codebooks) +
        ",\"profile\":" + signature_json(profile) +
        ",\"runtime_version\":" + python_json_string(runtime_version) +
        ",\"talker\":" + signature_json(talker_sig) + "}";
    return detail::sha256(reinterpret_cast<const std::uint8_t *>(identity.data()), identity.size());
}

std::vector<std::uint8_t> pack_rvq(const std::vector<std::int32_t> & codes) {
    constexpr int bits = 11;
    std::vector<std::uint8_t> out((codes.size() * bits + 7) / 8, 0);
    std::uint64_t acc = 0;
    int acc_bits = 0;
    std::size_t pos = 0;
    for (const auto code : codes) {
        if (code < 0 || code >= 2048) throw std::runtime_error("invalid RVQ code for cache");
        acc |= static_cast<std::uint64_t>(code) << acc_bits;
        acc_bits += bits;
        while (acc_bits >= 8) { out[pos++] = static_cast<std::uint8_t>(acc); acc >>= 8; acc_bits -= 8; }
    }
    if (acc_bits) out[pos] = static_cast<std::uint8_t>(acc);
    return out;
}

bool load_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             int expected_codebooks, VoiceConditioning & value) {
    const auto stem = dir / key;
    const auto spk = stem.string() + ".spk";
    const auto rvq = stem.string() + ".rvq";
    std::error_code ec;
    if (!std::filesystem::is_regular_file(spk, ec) || ec ||
        !std::filesystem::is_regular_file(rvq, ec) || ec) return false;
    const auto spk_size = std::filesystem::file_size(spk, ec);
    if (ec || spk_size != 1024 * sizeof(float)) return false;
    std::ifstream speaker(spk, std::ios::binary);
    value.speaker_embedding.resize(1024);
    speaker.read(reinterpret_cast<char *>(value.speaker_embedding.data()), 1024 * sizeof(float));
    if (!speaker || std::any_of(value.speaker_embedding.begin(), value.speaker_embedding.end(),
                                [](float x) { return !std::isfinite(x); })) { value = {}; return false; }
    const auto size = std::filesystem::file_size(rvq, ec);
    if (ec || size == 0 || size > 1024 * 1024) { value = {}; return false; }
    std::ifstream codes_file(rvq, std::ios::binary);
    std::vector<std::uint8_t> packed((std::istreambuf_iterator<char>(codes_file)), {});
    const std::size_t n_codes = packed.size() * 8 / 11;
    if (expected_codebooks <= 0 || n_codes == 0 || n_codes % expected_codebooks != 0 ||
        (n_codes + 10000ULL * expected_codebooks < n_codes) ||
        n_codes / expected_codebooks > 10000 || (n_codes * 11 + 7) / 8 != packed.size()) {
        value = {}; return false;
    }
    value.codes.resize(n_codes);
    std::uint64_t acc = 0;
    int acc_bits = 0;
    std::size_t pos = 0;
    for (std::size_t i = 0; i < n_codes; ++i) {
        while (acc_bits < 11 && pos < packed.size()) { acc |= std::uint64_t(packed[pos++]) << acc_bits; acc_bits += 8; }
        value.codes[i] = static_cast<std::int32_t>(acc & 2047); acc >>= 11; acc_bits -= 11;
    }
    value.codebooks = expected_codebooks;
    value.frames = static_cast<int>(n_codes / expected_codebooks);
    return true;
}

void save_conditioning_cache(const std::filesystem::path & dir, const std::string & key,
                             const std::string & persona_id, const std::string & profile_id,
                             const std::string & wav_path, const VoiceConditioning & value) {
    std::filesystem::create_directories(dir);
    std::filesystem::permissions(dir, std::filesystem::perms::owner_all,
                                 std::filesystem::perm_options::replace);
    const auto packed = pack_rvq(value.codes);
    const auto suffix = ".tmp-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count());
    const auto stem = dir / key;
    auto write_bytes = [](const std::filesystem::path & path, const void * data, std::size_t size) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (!out) throw std::runtime_error("cannot create voice cache file");
        out.write(static_cast<const char *>(data), static_cast<std::streamsize>(size));
        out.close();
        if (!out) throw std::runtime_error("cannot write voice cache file");
        std::filesystem::permissions(path, std::filesystem::perms::owner_read | std::filesystem::perms::owner_write,
                                     std::filesystem::perm_options::replace);
    };
    const auto spk_tmp = stem.string() + ".spk" + suffix;
    const auto rvq_tmp = stem.string() + ".rvq" + suffix;
    const auto json_tmp = stem.string() + ".json" + suffix;
    write_bytes(spk_tmp, value.speaker_embedding.data(), value.speaker_embedding.size() * sizeof(float));
    write_bytes(rvq_tmp, packed.data(), packed.size());
    boost::json::object metadata{{"persona_id", persona_id}, {"emotion_id", profile_id},
                                 {"reference_wav", std::filesystem::canonical(wav_path).string()},
                                 {"cache_key", key}};
    const auto metadata_text = boost::json::serialize(metadata) + "\n";
    write_bytes(json_tmp, metadata_text.data(), metadata_text.size());
    std::filesystem::rename(spk_tmp, stem.string() + ".spk");
    std::filesystem::rename(rvq_tmp, stem.string() + ".rvq");
    std::filesystem::rename(json_tmp, stem.string() + ".json");
}

struct Outgoing {
    std::string turn_id;
    bool binary = false;
    std::vector<std::uint8_t> payload;
    std::size_t audio_bytes = 0;
    std::size_t control_bytes = 0;
};

std::vector<float> read_reference_wav(const std::string & path) {
    std::error_code size_error;
    const auto file_size = std::filesystem::file_size(path, size_error);
    if (size_error || file_size > 20 * 1024 * 1024) {
        throw std::runtime_error("reference WAV is unavailable or exceeds the 20 MiB limit");
    }
    std::ifstream file(path, std::ios::binary);
    if (!file) throw std::runtime_error("cannot open reference WAV");
    std::vector<std::uint8_t> data((std::istreambuf_iterator<char>(file)), {});
    if (data.size() < 44 || std::string(data.begin(), data.begin() + 4) != "RIFF" ||
        std::string(data.begin() + 8, data.begin() + 12) != "WAVE") {
        throw std::runtime_error("reference must be a RIFF/WAVE PCM16 file");
    }
    auto u16 = [&data](std::size_t i) -> std::uint16_t {
        if (i + 2 > data.size()) throw std::runtime_error("truncated WAV header");
        return static_cast<std::uint16_t>(data[i] | (std::uint16_t(data[i + 1]) << 8));
    };
    auto u32 = [&data](std::size_t i) -> std::uint32_t {
        if (i + 4 > data.size()) throw std::runtime_error("truncated WAV header");
        return std::uint32_t(data[i]) | (std::uint32_t(data[i + 1]) << 8) |
               (std::uint32_t(data[i + 2]) << 16) | (std::uint32_t(data[i + 3]) << 24);
    };
    std::uint16_t format = 0, channels = 0, bits = 0;
    std::uint32_t rate = 0;
    std::size_t pcm_offset = 0, pcm_size = 0;
    for (std::size_t pos = 12; pos + 8 <= data.size();) {
        const std::string chunk(data.begin() + pos, data.begin() + pos + 4);
        const std::size_t size = u32(pos + 4);
        const std::size_t start = pos + 8;
        if (size > data.size() - start) throw std::runtime_error("truncated WAV chunk");
        if (chunk == "fmt ") {
            if (size < 16) throw std::runtime_error("invalid WAV format chunk");
            format = u16(start);
            channels = u16(start + 2);
            rate = u32(start + 4);
            bits = u16(start + 14);
        } else if (chunk == "data") {
            pcm_offset = start;
            pcm_size = size;
        }
        pos = start + size + (size & 1U);
    }
    if (format != 1 || channels != 1 || rate != 24000 || bits != 16 || pcm_size < 2 || (pcm_size & 1U)) {
        throw std::runtime_error("reference WAV must be mono, 24 kHz, signed PCM16 little-endian");
    }
    std::vector<float> samples(pcm_size / 2);
    for (std::size_t i = 0; i < samples.size(); ++i) {
        const std::int16_t sample = static_cast<std::int16_t>(u16(pcm_offset + i * 2));
        samples[i] = static_cast<float>(sample) / 32768.0f;
    }
    return samples;
}

using PersonaMap = std::map<std::string,
    std::map<std::string, std::shared_ptr<SharedServer::VoiceProfile>>>;

struct PersonaAssets {
    PersonaMap personas;
    std::set<std::string> emotion_catalog;
};

PersonaAssets discover_persona_assets(const std::filesystem::path & root,
                                      const std::string & default_persona_id,
                                      const std::string & reference_wav_override) {
    PersonaAssets assets;
    std::error_code ec;
    if (std::filesystem::is_directory(root, ec) && !ec) {
        assets.emotion_catalog = read_emotion_catalog(root / "catalog.json");
        for (const auto & persona_entry : std::filesystem::directory_iterator(root)) {
            if (!persona_entry.is_directory()) continue;
            const auto persona_id = persona_entry.path().filename().string();
            auto & profiles = assets.personas[persona_id];
            const auto reference_texts = read_reference_texts(persona_entry.path() / "reference_texts.json");
            for (const auto & profile_entry : std::filesystem::directory_iterator(persona_entry.path())) {
                if (!profile_entry.is_regular_file() || profile_entry.path().extension() != ".wav") continue;
                const auto profile_id = profile_entry.path().stem().string();
                if (assets.emotion_catalog.find(profile_id) == assets.emotion_catalog.end())
                    throw std::runtime_error("persona WAV uses an emotion absent from catalog.json");
                auto profile = std::make_shared<SharedServer::VoiceProfile>();
                profile->wav_path = std::filesystem::canonical(profile_entry.path()).string();
                profile->persona_id = persona_id;
                profile->profile_id = profile_id;
                profile->audio = read_reference_wav(profile->wav_path);
                profile->transcript = profile_transcript(profile_entry.path(), reference_texts);
                profiles.emplace(profile_id, std::move(profile));
            }
            if (profiles.find("neutral") == profiles.end())
                throw std::runtime_error("persona is missing required neutral.wav");
        }
    } else {
        assets.emotion_catalog.insert("neutral");
    }
    if (!reference_wav_override.empty()) {
        auto profile = std::make_shared<SharedServer::VoiceProfile>();
        profile->wav_path = std::filesystem::canonical(reference_wav_override).string();
        profile->persona_id = default_persona_id;
        profile->profile_id = "neutral";
        profile->audio = read_reference_wav(profile->wav_path);
        const auto wav = std::filesystem::path(reference_wav_override);
        const auto manifest = read_reference_texts(wav.parent_path() / "reference_texts.json");
        profile->transcript = profile_transcript(wav, manifest);
        assets.personas[default_persona_id]["neutral"] = std::move(profile);
    }
    const auto fallback = assets.personas.find(default_persona_id);
    if (fallback == assets.personas.end() || fallback->second.find("neutral") == fallback->second.end())
        throw std::runtime_error("default persona requires neutral.wav");
    return assets;
}

void refresh_persona_cache(SharedServer * server, std::string job_id) noexcept {
    try {
        auto assets = discover_persona_assets(server->personas_directory, server->default_persona_id,
                                              server->reference_wav_override);
        std::size_t total = 0;
        for (const auto & persona : assets.personas) total += persona.second.size();
        {
            std::lock_guard<std::mutex> lock(server->cache_status_mutex);
            server->cache_refresh_total = total;
            server->cache_refresh_completed = 0;
        }
        for (auto & persona : assets.personas) {
            for (auto & profile : persona.second) {
                auto & voice = *profile.second;
                const auto codebooks = server->runtime.num_codebooks();
                const auto key = conditioning_key(voice.wav_path, server->talker_path, server->codec_path,
                                                 server->runtime.version(), codebooks);
                std::string extraction_error;
                if (!server->runtime.extract_voice_conditioning(voice.audio, voice.conditioning, extraction_error))
                    throw std::runtime_error("conditioning extraction failed");
                save_conditioning_cache(server->cache_dir, key, persona.first, profile.first,
                                        voice.wav_path, voice.conditioning);
                voice.audio.clear();
                voice.audio.shrink_to_fit();
                std::lock_guard<std::mutex> lock(server->cache_status_mutex);
                ++server->cache_refresh_completed;
            }
        }
        {
            std::lock_guard<std::mutex> lock(server->assets_mutex);
            server->personas.swap(assets.personas);
            server->emotion_catalog.swap(assets.emotion_catalog);
        }
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "completed";
        server->cache_refresh_error.clear();
        (void) job_id;
    } catch (const std::exception &) {
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "failed";
        server->cache_refresh_error = "cache_refresh_failed";
    } catch (...) {
        std::lock_guard<std::mutex> lock(server->cache_status_mutex);
        server->cache_refresh_state = "failed";
        server->cache_refresh_error = "cache_refresh_failed";
    }
    server->cache_refreshing.store(false, std::memory_order_release);
    server->admission->release_maintenance();
}

json::object cache_status_document(const SharedServer & server) {
    std::lock_guard<std::mutex> lock(server.cache_status_mutex);
    return json::object{{"type", "cache_status"}, {"job_id", server.cache_refresh_job_id},
                        {"state", server.cache_refresh_state},
                        {"completed_profiles", server.cache_refresh_completed},
                        {"total_profiles", server.cache_refresh_total},
                        {"error_code", server.cache_refresh_error}};
}

bool start_cache_refresh(SharedServer & server, std::string & job_id) {
    if (!server.ready || !server.admission->try_acquire_maintenance()) return false;
    if (server.cache_refresh_thread.joinable()) server.cache_refresh_thread.join();
    {
        std::lock_guard<std::mutex> lock(server.cache_status_mutex);
        job_id = "refresh-" + std::to_string(++server.cache_refresh_sequence);
        server.cache_refresh_job_id = job_id;
        server.cache_refresh_state = "running";
        server.cache_refresh_error.clear();
        server.cache_refresh_total = 0;
        server.cache_refresh_completed = 0;
        server.cache_refreshing.store(true, std::memory_order_release);
    }
    try {
        server.cache_refresh_thread = std::thread(refresh_persona_cache, &server, job_id);
    } catch (...) {
        server.cache_refreshing.store(false, std::memory_order_release);
        server.admission->release_maintenance();
        std::lock_guard<std::mutex> lock(server.cache_status_mutex);
        server.cache_refresh_state = "failed";
        server.cache_refresh_error = "cache_refresh_failed";
        return false;
    }
    return true;
}

json::object error_event(std::string code, std::string message, const std::string & turn_id = {}) {
    json::object event{{"type", "error"}, {"code", std::move(code)}, {"message", std::move(message)}};
    if (!turn_id.empty()) event["turn_id"] = turn_id;
    return event;
}

class Session : public std::enable_shared_from_this<Session> {
public:
    Session(tcp::socket socket, std::shared_ptr<SharedServer> server, net::io_context & ioc)
        : ws_(std::move(socket)), strand_(net::make_strand(ioc)), debug_timer_(strand_),
          server_(std::move(server)),
          core_(server_->limits, server_->admission) {
        core_.set_service_state(server_->ready ? ServiceState::ready : ServiceState::loading);
        ws_.read_message_max(kMaxMessageBytes);
    }

    void start() {
        auto self = shared_from_this();
        http::async_read(ws_.next_layer(), http_buffer_, request_, net::bind_executor(
            strand_, [self](beast::error_code ec, std::size_t) {
                if (ec) return self->close();
                const auto target = self->request_.target();
                if (target == "/v1/debug") {
                    if (self->request_[http::field::sec_websocket_protocol] != kDebugSubprotocol) {
                        self->respond_http(http::status::bad_request,
                            "{\"error\":\"expected WebSocket subprotocol sura.debug.v1\"}");
                        return;
                    }
                    websocket::stream_base::timeout timeouts;
                    timeouts.handshake_timeout = std::chrono::seconds(30);
                    timeouts.idle_timeout = std::chrono::seconds(self->server_->websocket_idle_timeout_seconds);
                    timeouts.keep_alive_pings = true;
                    self->ws_.set_option(timeouts);
                    self->ws_.set_option(websocket::stream_base::decorator([](websocket::response_type & response) {
                        response.set(http::field::sec_websocket_protocol, kDebugSubprotocol);
                        response.set(http::field::server, "sura-server");
                    }));
                    self->ws_.async_accept(self->request_, net::bind_executor(self->strand_,
                        [self](beast::error_code accept_ec) {
                            if (accept_ec) return self->close();
                            self->debug_subscriber_ = true;
                            debug_add_observer(*self->server_);
                            self->read();
                            self->write_debug_snapshot();
                        }));
                    return;
                }
                if (target == "/v1/cache/refresh") {
                    if (!authorized_request(self->request_, self->server_->api_key)) {
                        self->respond_http(http::status::unauthorized,
                            json::serialize(json::object{{"error", "unauthorized"}}));
                    } else if (self->request_.method() != http::verb::post) {
                        self->respond_http(http::status::method_not_allowed,
                            json::serialize(json::object{{"error", "method_not_allowed"}}));
                    } else if (!self->request_.body().empty()) {
                        self->respond_http(http::status::bad_request,
                            json::serialize(json::object{{"error", "body_not_allowed"}}));
                    } else if (!self->server_->ready) {
                        self->respond_http(http::status::service_unavailable,
                            json::serialize(json::object{{"error", "model_unavailable"}}));
                    } else {
                        std::string job_id;
                        if (!start_cache_refresh(*self->server_, job_id)) {
                            self->respond_http(http::status::conflict,
                                json::serialize(json::object{{"error", "busy"},
                                                             {"message", "inference or cache refresh is active"}}));
                        } else {
                            self->respond_http(http::status::accepted,
                                json::serialize(json::object{{"type", "cache_refresh"},
                                                             {"job_id", job_id}, {"state", "running"},
                                                             {"status_path", "/v1/cache/status"}}));
                        }
                    }
                    return;
                }
                if (target == "/v1/admin/restart") {
                    if (!authorized_request(self->request_, self->server_->api_key)) {
                        self->respond_http(http::status::unauthorized,
                            json::serialize(json::object{{"error", "unauthorized"}}));
                    } else if (self->request_.method() != http::verb::post) {
                        self->respond_http(http::status::method_not_allowed,
                            json::serialize(json::object{{"error", "method_not_allowed"}}));
                    } else if (!self->request_.body().empty()) {
                        self->respond_http(http::status::bad_request,
                            json::serialize(json::object{{"error", "body_not_allowed"}}));
                    } else if (self->server_->cache_refreshing.load(std::memory_order_relaxed) ||
                               !self->server_->admission->try_acquire_maintenance()) {
                        self->respond_http(http::status::conflict,
                            json::serialize(json::object{{"error", "busy"},
                                {"message", "restart refused while inference or cache maintenance is active"}}));
                    } else {
                        self->server_->restart_pending.store(true, std::memory_order_relaxed);
                        self->respond_http(http::status::accepted,
                            json::serialize(json::object{{"type", "restart"}, {"state", "accepted"},
                                {"message", "server will restart with its current configuration"}}));
                        restart_requested.store(true, std::memory_order_relaxed);
                    }
                    return;
                }
                if (target == "/v1/settings") {
                    if (self->request_.method() == http::verb::get) {
                        self->respond_http(http::status::ok, json::serialize(json::object{
                            {"backend", self->server_->backend},
                            {"blas_vendor", SURA_SERVER_BLAS_VENDOR},
                            {"available_backends", SURA_SERVER_HAS_BLAS
                                ? json::array{"cpu", "blas"} : json::array{"cpu"}},
                            {"execution_mode", self->server_->execution_mode},
                            {"talker", self->server_->talker_path}, {"codec", self->server_->codec_path},
                            {"models_dir", self->server_->models_search_directory},
                            {"personas_dir", self->server_->personas_directory},
                            {"cache_dir", self->server_->cache_dir},
                            {"persona_wav", self->server_->reference_wav_override},
                            {"persona_id", self->server_->default_persona_id},
                            {"host", self->server_->listen_host}, {"port", self->server_->listen_port},
                            {"reference_conditioning", self->server_->reference_conditioning == "icl" ? "icl" : "speaker-only"},
                            {"talker_threads", self->server_->talker_threads},
                            {"codec_threads", self->server_->codec_threads},
                            {"stream_frames", self->server_->stream_frames},
                            {"max_audio_queue_bytes", self->server_->max_queued_audio_bytes},
                            {"websocket_idle_timeout_seconds", self->server_->websocket_idle_timeout_seconds},
                            {"restart_required", false}}));
                    } else if (self->request_.method() != http::verb::put) {
                        self->respond_http(http::status::method_not_allowed,
                            json::serialize(json::object{{"error", "method_not_allowed"}}));
                    } else if (!authorized_request(self->request_, self->server_->api_key)) {
                        self->respond_http(http::status::unauthorized,
                            json::serialize(json::object{{"error", "unauthorized"}}));
                    } else {
                        try {
                            beast::error_code parse_error;
                            auto body = json::parse(self->request_.body(), parse_error);
                            if (parse_error || !body.is_object()) throw std::invalid_argument("expected JSON object");
                            std::map<std::string, std::string> updates;
                            const auto & values = body.as_object();
                            if (const auto it = values.find("backend"); it != values.end()) {
                                if (!it->value().is_string()) throw std::invalid_argument("backend must be a string");
                                const std::string v(it->value().as_string());
                                if (v != "cpu" && v != "blas") throw std::invalid_argument("backend must be cpu or blas");
                                if (v == "blas" && !SURA_SERVER_HAS_BLAS)
                                    throw std::invalid_argument("this server build has no BLAS backend");
                                updates["SURA_BACKEND"] = v;
                            }
                            if (const auto it = values.find("execution_mode"); it != values.end()) {
                                if (!it->value().is_string()) throw std::invalid_argument("execution_mode must be a string");
                                const std::string v(it->value().as_string());
                                if (v != "overlap" && v != "serialized")
                                    throw std::invalid_argument("execution_mode must be overlap or serialized");
                                updates["SURA_EXECUTION_MODE"] = v;
                            }
                            const std::pair<const char *, const char *> string_settings[] = {
                                {"talker", "SURA_TALKER"}, {"codec", "SURA_CODEC"},
                                {"models_dir", "SURA_MODELS_DIR"}, {"personas_dir", "SURA_PERSONAS_DIR"},
                                {"cache_dir", "SURA_CACHE_DIR"}, {"persona_wav", "SURA_PERSONA_WAV"},
                                {"persona_id", "SURA_PERSONA_ID"}};
                            for (const auto & [name, env] : string_settings) {
                                const auto it = values.find(name);
                                if (it == values.end()) continue;
                                if (!it->value().is_string()) throw std::invalid_argument(std::string(name) + " must be a string");
                                const std::string v(it->value().as_string());
                                const bool optional = std::string(name) == "persona_wav";
                                if ((!optional && v.empty()) || v.size() > 4096 || v.find_first_of("\r\n=") != std::string::npos)
                                    throw std::invalid_argument(std::string(name) + " must be nonempty and contain no newline or '='");
                                updates[env] = v;
                            }
                            if (const auto it = values.find("host"); it != values.end()) {
                                if (!it->value().is_string()) throw std::invalid_argument("host must be a string");
                                const std::string host(it->value().as_string());
                                (void) net::ip::make_address(host);
                                updates["SURA_HOST"] = host;
                            }
                            if (const auto it = values.find("reference_conditioning"); it != values.end()) {
                                if (!it->value().is_string()) throw std::invalid_argument("reference_conditioning must be a string");
                                const std::string v(it->value().as_string());
                                if (v != "speaker-only" && v != "icl") throw std::invalid_argument("reference_conditioning must be speaker-only or icl");
                                updates["SURA_REFERENCE_CONDITIONING"] = v;
                            }
                            auto integer = [&](const char * name, const char * env, int maximum) {
                                const auto it = values.find(name);
                                if (it == values.end()) return;
                                if (!it->value().is_int64()) throw std::invalid_argument(std::string(name) + " must be an integer");
                                const auto v = it->value().as_int64();
                                if (v < 0 || v > maximum) throw std::invalid_argument(std::string(name) + " is out of range");
                                updates[env] = std::to_string(v);
                            };
                            integer("talker_threads", "SURA_THREADS", 256);
                            integer("codec_threads", "SURA_CODEC_THREADS", 256);
                            integer("stream_frames", "SURA_STREAM_FRAMES", 8);
                            integer("max_audio_queue_bytes", "SURA_MAX_AUDIO_QUEUE_BYTES", 64 * 1024 * 1024);
                            integer("websocket_idle_timeout_seconds", "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS", 86400);
                            integer("port", "SURA_PORT", 65535);
                            if (updates.count("SURA_PORT") && updates["SURA_PORT"] == "0")
                                throw std::invalid_argument("port must be 1..65535");
                            if (updates.empty()) throw std::invalid_argument("no supported settings supplied");
                            if (updates.count("SURA_STREAM_FRAMES") && updates["SURA_STREAM_FRAMES"] != "1" &&
                                updates["SURA_STREAM_FRAMES"] != "2" && updates["SURA_STREAM_FRAMES"] != "4" &&
                                updates["SURA_STREAM_FRAMES"] != "8")
                                throw std::invalid_argument("stream_frames must be 1, 2, 4, or 8");
                            if (updates.count("SURA_MAX_AUDIO_QUEUE_BYTES") &&
                                std::stoul(updates["SURA_MAX_AUDIO_QUEUE_BYTES"]) < 65536)
                                throw std::invalid_argument("max_audio_queue_bytes must be at least 65536");
                            if (self->server_->cache_refreshing.load() ||
                                !self->server_->admission->try_acquire_maintenance()) {
                                self->respond_http(http::status::conflict,
                                    json::serialize(json::object{{"error", "busy"}}));
                            } else {
                                persist_runtime_settings(updates);
                                self->server_->restart_pending.store(true);
                                {
                                    std::lock_guard<std::mutex> lock(restart_args_mutex);
                                    restart_args.clear();
                                    for (const auto & [key, value] : updates) {
                                        const char * option = key == "SURA_BACKEND" ? "--backend" :
                                            key == "SURA_EXECUTION_MODE" ? "--execution-mode" :
                                            key == "SURA_TALKER" ? "--talker" :
                                            key == "SURA_CODEC" ? "--codec" :
                                            key == "SURA_MODELS_DIR" ? "--models-dir" :
                                            key == "SURA_PERSONAS_DIR" ? "--personas-dir" :
                                            key == "SURA_CACHE_DIR" ? "--cache-dir" :
                                            key == "SURA_PERSONA_WAV" ? "--persona-wav" :
                                            key == "SURA_PERSONA_ID" ? "--persona-id" :
                                            key == "SURA_HOST" ? "--host" :
                                            key == "SURA_PORT" ? "--port" :
                                            key == "SURA_REFERENCE_CONDITIONING" ? "--reference-conditioning" :
                                            key == "SURA_MAX_AUDIO_QUEUE_BYTES" ? "--max-audio-queue-bytes" :
                                            key == "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS" ? "--websocket-idle-timeout-seconds" :
                                            key == "SURA_THREADS" ? "--threads" :
                                            key == "SURA_CODEC_THREADS" ? "--codec-threads" : "--stream-frames";
                                        restart_args.emplace_back(option);
                                        restart_args.push_back(value);
                                    }
                                }
                                self->respond_http(http::status::accepted,
                                    json::serialize(json::object{{"type", "settings_update"},
                                        {"state", "restart_pending"}, {"settings", body},
                                        {"message", "settings saved to .env; server restarting"}}));
                                restart_requested.store(true);
                            }
                        } catch (const std::exception & error) {
                            self->respond_http(http::status::bad_request,
                                json::serialize(json::object{{"error", error.what()}}));
                        }
                    }
                    return;
                }
                if (target == "/v1/cache/status") {
                    if (self->request_.method() != http::verb::get) {
                        self->respond_http(http::status::method_not_allowed,
                            json::serialize(json::object{{"error", "method_not_allowed"}}));
                    } else {
                        self->respond_http(http::status::ok,
                            json::serialize(cache_status_document(*self->server_)));
                    }
                    return;
                }
                if (target == "/" || target == "/health/live" || target == "/health/ready" ||
                    target == "/v1/info" || target == "/v1/catalog" || target == "/v1/models") {
                    if (self->request_.method() != http::verb::get) {
                        self->respond_http(http::status::method_not_allowed,
                            json::serialize(json::object{{"error", "method_not_allowed"}}));
                    } else if (target == "/") {
                        self->respond_http(http::status::ok,
                            json::serialize(discovery_document(*self->server_)));
                    } else if (target == "/health/live") {
                        self->respond_http(http::status::ok,
                            json::serialize(json::object{{"status", "alive"}, {"service", "sura-server"}}));
                    } else if (target == "/health/ready") {
                        const auto status = self->server_->ready ? http::status::ok : http::status::service_unavailable;
                        self->respond_http(status, json::serialize(json::object{
                            {"status", self->server_->ready ? "ready" : "not_ready"},
                            {"reason_code", self->server_->ready ? "ready" : "model_unavailable"}}));
                    } else if (target == "/v1/info") {
                        self->respond_http(http::status::ok,
                            json::serialize(info_document(*self->server_)));
                    } else if (target == "/v1/models") {
                        self->respond_http(http::status::ok,
                            json::serialize(models_document(*self->server_)));
                    } else {
                        self->respond_http(http::status::ok,
                            json::serialize(catalog_document(*self->server_)));
                    }
                    return;
                }
                if (self->request_.target() != "/v1/tts") {
                    self->respond_http(http::status::not_found,
                        "{\"error\":\"not_found\"}");
                    return;
                }
                if (self->request_[http::field::sec_websocket_protocol] != kSubprotocol) {
                    self->respond_http(http::status::bad_request,
                        "{\"error\":\"expected WebSocket path /v1/tts and subprotocol sura.tts.v1\"}");
                    return;
                }
                websocket::stream_base::timeout timeouts;
                timeouts.handshake_timeout = std::chrono::seconds(30);
                timeouts.idle_timeout = std::chrono::seconds(self->server_->websocket_idle_timeout_seconds);
                timeouts.keep_alive_pings = true;
                self->ws_.set_option(timeouts);
                self->ws_.set_option(websocket::stream_base::decorator([](websocket::response_type & response) {
                    response.set(http::field::sec_websocket_protocol, kSubprotocol);
                    response.set(http::field::server, "sura-server");
                }));
                self->ws_.async_accept(self->request_, net::bind_executor(self->strand_,
                    [self](beast::error_code accept_ec) {
                        if (accept_ec) return self->close();
                        if (self->server_->ready) {
                            self->enqueue_json(json::object{{"type", "ready"}, {"protocol_version", 1},
                                                            {"sample_rate", 24000}, {"channels", 1},
                                                            {"encoding", "s16le"}});
                        } else {
                            self->enqueue_json(json::object{{"type", "not_ready"},
                                                            {"code", "model_unavailable"},
                                                            {"message", self->server_->startup_error},
                                                            {"protocol_version", 1}});
                        }
                        self->read();
                    }));
            }));
    }

    void shutdown() {
        auto self = shared_from_this();
        net::post(strand_, [self] { self->connected_ = false; self->close(); });
    }

private:
    void respond_http(http::status status, std::string body) {
        rejection_.version(11);
        rejection_.result(status);
        rejection_.set(http::field::content_type, "application/json; charset=utf-8");
        rejection_.set(http::field::cache_control, "no-store");
        rejection_.set(http::field::server, "sura-server");
        rejection_.keep_alive(false);
        rejection_.body() = std::move(body);
        rejection_.prepare_payload();
        auto self = shared_from_this();
        http::async_write(ws_.next_layer(), rejection_, net::bind_executor(strand_,
            [self](beast::error_code, std::size_t) { self->close(); }));
    }

    void read() {
        auto self = shared_from_this();
        ws_.async_read(read_buffer_, net::bind_executor(strand_, [self](beast::error_code ec, std::size_t) {
            if (ec) {
                self->connected_ = false;
                if (self->current_) self->current_->cancel.store(true, std::memory_order_relaxed);
                self->close();
                return;
            }
            const bool is_text = self->ws_.got_text();
            const auto body = beast::buffers_to_string(self->read_buffer_.data());
            self->read_buffer_.consume(self->read_buffer_.size());
            if (self->debug_subscriber_) {
                if (!is_text || body == "unsubscribe") return self->close();
            } else if (!is_text) {
                self->enqueue_json(error_event("invalid_message", "control messages must be JSON text"));
            } else {
                self->handle_json(body);
            }
            self->read();
        }));
    }

    void handle_json(const std::string & body) {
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
            std::shared_ptr<SharedServer::VoiceProfile> selected_profile;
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
            std::shared_ptr<SharedServer::VoiceProfile> selected_profile;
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

    void launch_worker(const std::shared_ptr<TurnWork> & task) {
        auto self = shared_from_this();
        worker_done_ = false;
        cancel_waiting_ = false;
        server_->active_workers.fetch_add(1, std::memory_order_relaxed);
        worker_thread_ = std::thread([self, task] { self->run_turn(task); });
    }

    void run_turn(const std::shared_ptr<TurnWork> & task) {
        std::string pending;
        std::uint32_t sequence = 0;
        std::uint32_t segment_index = 0;
        std::vector<Outgoing> dialogue_segment;
        std::size_t dialogue_segment_bytes = 0;
        std::string failure;
        int status = 0;
        auto self = shared_from_this();
        auto flush_dialogue_segment = [&](bool announce_segment, const std::string & segment_text = std::string{}) {
            if (dialogue_segment.empty()) return true;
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
            if (announce_segment) ++segment_index;
            const auto segment_persona = task->voice->persona_id;
            const auto segment_emotion = task->voice->profile_id;
            json::object ready_event{{"type", "segment_ready"}, {"turn_id", task->id},
                {"segment_index", current_segment_index}, {"first_audio_sequence", first_sequence},
                {"next_audio_sequence", next_sequence}, {"persona_id", segment_persona},
                {"emotion_id", segment_emotion}, {"text", segment_text}};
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
                    for (const auto & frame : frames) self->release_audio(frame.audio_bytes);
                    return;
                }
                if (announce_segment) self->enqueue_json(std::move(ready_event));
                for (auto & frame : frames) self->outgoing_.push_back(std::move(frame));
                self->write();
            });
            return true;
        };
        auto emit_audio = [self, task, &sequence, &dialogue_segment, &dialogue_segment_bytes]
                          (const float * samples, int count) {
            if (task->cancel.load(std::memory_order_relaxed)) return false;
            debug_add_audio(*self->server_, task->id, count);
            const auto pcm_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
            const auto queued_bytes = 11 + task->id.size() + pcm_bytes;
            if (task->delivery_mode == TurnWork::DeliveryMode::dialogue) {
                if (dialogue_segment_bytes + queued_bytes > kMaxDialogueSegmentBytes) {
                    task->output_backpressure.store(true, std::memory_order_relaxed);
                    return false;
                }
                auto frame = self->make_audio_frame(task->id, sequence++, samples, count);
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
                auto frame = self->make_audio_frame(task->id, sequence++, samples, count);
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
            if (segment.empty() || task->cancel.load(std::memory_order_relaxed)) return true;
            debug_set_segment(*server_, task->id, segment);
            status = server_->runtime.synthesize_stream(segment, task->voice->conditioning,
                task->voice->transcript, task->cancel, emit_audio, failure);
            debug_set_phase(*server_, task->id, status == 0 ? "waiting_for_text" : "failed");
            if (status != 0) return false;
            return task->delivery_mode != TurnWork::DeliveryMode::dialogue ||
                   flush_dialogue_segment(true, segment);
        };
        auto insert_silence = [&](std::uint32_t duration_ms) {
            const auto first_audio_sequence = sequence;
            std::vector<float> silence(static_cast<std::size_t>(kSilenceChunkSamples), 0.0f);
            std::uint32_t remaining_samples = duration_ms * 24;
            debug_set_phase(*server_, task->id, "inserting_silence");
            while (remaining_samples != 0) {
                if (task->cancel.load(std::memory_order_relaxed)) return false;
                const int count = static_cast<int>(std::min<std::uint32_t>(
                    remaining_samples, static_cast<std::uint32_t>(silence.size())));
                if (!emit_audio(silence.data(), count)) return false;
                remaining_samples -= static_cast<std::uint32_t>(count);
            }
            if (task->delivery_mode == TurnWork::DeliveryMode::dialogue &&
                !flush_dialogue_segment(false)) return false;
            debug_set_phase(*server_, task->id, "waiting_for_text");
            auto self = shared_from_this();
            const auto next_audio_sequence = sequence;
            net::post(strand_, [self, task, first_audio_sequence, next_audio_sequence, duration_ms] {
                if (!self->connected_ || task->cancel.load(std::memory_order_relaxed)) return;
                self->enqueue_json(json::object{{"type", "silence_inserted"},
                    {"turn_id", task->id}, {"duration_ms", duration_ms},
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
                task->cv.wait(lock, [&] { return task->cancel.load(std::memory_order_relaxed) ||
                                                 !task->input.empty() || task->input_ended; });
                if (task->cancel.load(std::memory_order_relaxed)) break;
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
                if (!synthesize(pending)) break;
                pending.clear();
                if (task->cancel.load(std::memory_order_relaxed)) break;
                task->voice = input.voice;
                debug_change_profile(*server_, task->id, input.persona_id, input.emotion_id);
                auto self = shared_from_this();
                const auto next_audio_sequence = sequence;
                net::post(strand_, [self, task, input = std::move(input), next_audio_sequence]() mutable {
                    if (!self->connected_ || task->cancel.load(std::memory_order_relaxed)) return;
                    self->enqueue_json(json::object{{"type", "profile_changed"},
                        {"turn_id", task->id}, {"persona_id", input.persona_id},
                        {"emotion_id", input.emotion_id}, {"next_audio_sequence", next_audio_sequence}});
                });
                continue;
            }
            if (has_input && input.kind == TurnWork::Input::Kind::silence) {
                if (!synthesize(pending)) break;
                pending.clear();
                if (task->cancel.load(std::memory_order_relaxed)) break;
                if (!insert_silence(input.duration_ms)) break;
                continue;
            }
            if (has_input) pending += input.text;
            if (has_input && !input.text.empty()) debug_set_phase(*server_, task->id, "buffering_text");
            for (;;) {
                const auto lf_delimiter = pending.find("\n\n");
                const auto crlf_delimiter = pending.find("\r\n\r\n");
                const bool crlf = crlf_delimiter != std::string::npos &&
                                  (lf_delimiter == std::string::npos || crlf_delimiter <= lf_delimiter);
                const auto delimiter = crlf ? crlf_delimiter : lf_delimiter;
                if (delimiter == std::string::npos) break;
                std::string paragraph = pending.substr(0, delimiter);
                pending.erase(0, delimiter + (crlf ? 4 : 2));
                if (!synthesize(paragraph)) break;
            }
            if (status != 0 || task->cancel.load(std::memory_order_relaxed)) break;
            if (ended) {
                if (!synthesize(pending)) break;
                break;
            }
        }
        net::post(strand_, [self, task, status, failure = std::move(failure)]() mutable {
            self->worker_finished(task, status, std::move(failure));
        });
    }

    Outgoing make_audio_frame(const std::string & id, std::uint32_t sequence,
                              const float * samples, int count) {
        Outgoing frame;
        frame.turn_id = id;
        frame.binary = true;
        frame.audio_bytes = static_cast<std::size_t>(std::max(count, 0)) * 2;
        frame.payload.reserve(11 + id.size() + frame.audio_bytes);
        frame.payload.insert(frame.payload.end(), {'S', 'U', 'R', 'A', 1,
            static_cast<std::uint8_t>((id.size() >> 8) & 0xff), static_cast<std::uint8_t>(id.size() & 0xff),
            static_cast<std::uint8_t>((sequence >> 24) & 0xff), static_cast<std::uint8_t>((sequence >> 16) & 0xff),
            static_cast<std::uint8_t>((sequence >> 8) & 0xff), static_cast<std::uint8_t>(sequence & 0xff)});
        frame.payload.insert(frame.payload.end(), id.begin(), id.end());
        for (int i = 0; i < count; ++i) {
            const float clipped = std::max(-1.0f, std::min(1.0f, samples[i]));
            const auto pcm = static_cast<std::int16_t>(clipped < 0 ? clipped * 32768.0f : clipped * 32767.0f);
            const auto bits = static_cast<std::uint16_t>(pcm);
            frame.payload.push_back(static_cast<std::uint8_t>(bits & 0xff));
            frame.payload.push_back(static_cast<std::uint8_t>((bits >> 8) & 0xff));
        }
        return frame;
    }

    bool reserve_audio(std::size_t bytes) {
        auto current = queued_audio_bytes_.load(std::memory_order_relaxed);
        while (current + bytes <= server_->max_queued_audio_bytes) {
            if (queued_audio_bytes_.compare_exchange_weak(current, current + bytes,
                                                          std::memory_order_relaxed)) return true;
        }
        return false;
    }

    void release_audio(std::size_t bytes) {
        queued_audio_bytes_.fetch_sub(bytes, std::memory_order_relaxed);
    }

    void worker_finished(const std::shared_ptr<TurnWork> & task, int status, std::string failure) {
        if (current_ != task) return;
        if (worker_thread_.joinable()) worker_thread_.join();
        server_->active_workers.fetch_sub(1, std::memory_order_relaxed);
        worker_done_ = true;
        if (!connected_) {
            core_.fail(task->id);
            debug_finish_turn(*server_, task->id, "disconnected");
            current_.reset();
            return;
        }
        if (task->cancel.load(std::memory_order_relaxed) || cancel_waiting_) {
            maybe_finish_cancel();
            return;
        }
        if (task->output_backpressure.load(std::memory_order_relaxed)) {
            drop_audio(task->id);
            core_.fail(task->id);
            debug_finish_turn(*server_, task->id, "failed");
            std::cerr << "sura-server output_backpressure limit_bytes="
                      << server_->max_queued_audio_bytes << '\n';
            enqueue_json(error_event("output_backpressure", "audio output queue limit exceeded", task->id));
            current_.reset();
            return;
        }
        if (status != 0) {
            drop_audio(task->id);
            core_.fail(task->id);
            debug_finish_turn(*server_, task->id, "failed");
            enqueue_json(error_event("inference_failed", failure.empty() ? "native synthesis failed" : failure, task->id));
            current_.reset();
            return;
        }
        if (core_.complete(task->id) != CoreStatus::accepted) {
            core_.fail(task->id);
            debug_finish_turn(*server_, task->id, "failed");
            enqueue_json(error_event("internal_state", "turn could not be completed", task->id));
        } else {
            debug_finish_turn(*server_, task->id, "completed");
            enqueue_json(json::object{{"type", "turn_complete"}, {"turn_id", task->id}});
        }
        current_.reset();
    }

    void maybe_finish_cancel() {
        if (!cancel_waiting_ || !worker_done_ || !current_) return;
        drop_audio(current_->id);
        if (writing_turn_ == current_->id) return;
        const auto id = current_->id;
        const auto result = core_.acknowledge_cancel_after_output_fence(id);
        debug_finish_turn(*server_, id, result == CoreStatus::accepted ? "cancelled" : "failed");
        if (result == CoreStatus::accepted) enqueue_json(json::object{{"type", "cancelled"}, {"turn_id", id}});
        else enqueue_json(error_event("cancel_failed", "output fence could not be confirmed", id));
        current_.reset();
        cancel_waiting_ = false;
        worker_done_ = false;
    }

    void drop_audio(const std::string & id) {
        auto it = outgoing_.begin();
        if (writing_ && it != outgoing_.end()) ++it;
        for (; it != outgoing_.end();) {
            if (it->binary && it->turn_id == id) {
                release_audio(it->audio_bytes);
                it = outgoing_.erase(it);
            } else ++it;
        }
    }

    void enqueue_json(json::object event) {
        const auto text = json::serialize(event);
        auto current = queued_control_bytes_.load(std::memory_order_relaxed);
        while (current + text.size() <= kMaxQueuedControlBytes) {
            if (queued_control_bytes_.compare_exchange_weak(current, current + text.size(),
                                                            std::memory_order_relaxed)) break;
        }
        if (current + text.size() > kMaxQueuedControlBytes) {
            connected_ = false;
            close();
            return;
        }
        Outgoing message;
        message.payload.assign(text.begin(), text.end());
        message.control_bytes = text.size();
        outgoing_.push_back(std::move(message));
        write();
    }

    void write() {
        if (writing_ || outgoing_.empty() || !connected_) return;
        writing_ = true;
        writing_turn_ = outgoing_.front().binary ? outgoing_.front().turn_id : std::string{};
        ws_.binary(outgoing_.front().binary);
        auto self = shared_from_this();
        ws_.async_write(net::buffer(outgoing_.front().payload), net::bind_executor(strand_,
            [self](beast::error_code ec, std::size_t) {
                const auto completed_turn = self->writing_turn_;
                if (!self->outgoing_.empty() && self->outgoing_.front().binary)
                    self->release_audio(self->outgoing_.front().audio_bytes);
                else if (!self->outgoing_.empty())
                    self->queued_control_bytes_.fetch_sub(self->outgoing_.front().control_bytes,
                                                          std::memory_order_relaxed);
                if (!self->outgoing_.empty()) self->outgoing_.pop_front();
                self->writing_ = false;
                self->writing_turn_.clear();
                if (ec) {
                    self->connected_ = false;
                    if (self->current_) self->current_->cancel.store(true, std::memory_order_relaxed);
                    self->close();
                    return;
                }
                if (self->cancel_waiting_ && completed_turn == self->current_id()) self->maybe_finish_cancel();
                self->write();
            }));
    }

    void write_debug_snapshot() {
        if (!connected_ || closed_ || !debug_subscriber_ || debug_writing_) return;
        debug_payload_ = json::serialize(debug_snapshot(*server_, debug_text_cursor_));
        debug_writing_ = true;
        ws_.text(true);
        auto self = shared_from_this();
        ws_.async_write(net::buffer(debug_payload_), net::bind_executor(strand_,
            [self](beast::error_code ec, std::size_t) {
                self->debug_writing_ = false;
                if (ec) {
                    self->connected_ = false;
                    self->close();
                    return;
                }
                self->debug_timer_.expires_after(std::chrono::milliseconds(250));
                self->debug_timer_.async_wait(net::bind_executor(self->strand_,
                    [self](beast::error_code timer_ec) {
                        if (!timer_ec) self->write_debug_snapshot();
                    }));
            }));
    }

    std::string current_id() const { return current_ ? current_->id : std::string{}; }

    void close() {
        if (closed_) return;
        closed_ = true;
        connected_ = false;
        beast::error_code timer_ec;
        debug_timer_.cancel(timer_ec);
        if (debug_subscriber_) {
            debug_subscriber_ = false;
            debug_remove_observer(*server_);
        }
        if (current_) current_->cancel.store(true, std::memory_order_relaxed);
        if (current_) {
            std::lock_guard<std::mutex> lock(current_->mutex);
            current_->cv.notify_all();
        }
        server_->connections.fetch_sub(1, std::memory_order_relaxed);
        beast::error_code ignored;
        ws_.next_layer().shutdown(tcp::socket::shutdown_both, ignored);
        ws_.next_layer().close(ignored);
    }

    websocket::stream<tcp::socket> ws_;
    net::strand<net::io_context::executor_type> strand_;
    net::steady_timer debug_timer_;
    std::shared_ptr<SharedServer> server_;
    ProtocolCore core_;
    beast::flat_buffer http_buffer_;
    beast::flat_buffer read_buffer_;
    http::request<http::string_body> request_;
    http::response<http::string_body> rejection_;
    std::deque<Outgoing> outgoing_;
    std::shared_ptr<TurnWork> current_;
    std::atomic<std::size_t> queued_audio_bytes_{0};
    std::atomic<std::size_t> queued_control_bytes_{0};
    std::string writing_turn_;
    std::string debug_payload_;
    std::size_t debug_text_cursor_ = 0;
    bool writing_ = false;
    bool worker_done_ = false;
    bool cancel_waiting_ = false;
    bool connected_ = true;
    bool closed_ = false;
    bool debug_subscriber_ = false;
    bool debug_writing_ = false;
    std::thread worker_thread_;
};

} // namespace
} // namespace sura_server

namespace {

void print_help() {
    std::cout << "Usage: sura-server [--talker FILE --codec FILE] [--persona-wav FILE] [options]\n"
              << "  --env-file FILE       load SURA_* defaults (default: .env if present)\n"
              << "  --models-dir DIR      local model search path (default: /app/models)\n"
              << "  --personas-dir DIR    persona catalog path (default: /app/personas)\n"
              << "  --cache-dir DIR       persistent conditioning cache (default: cache/conditioning)\n"
              << "  --persona-id ID       configured persona name (default: default)\n"
              << "  --host ADDRESS        bind address (default: 127.0.0.1)\n"
              << "  --port PORT           WebSocket port (default: 1129)\n"
              << "  --backend cpu|blas    inference backend (default: SURA_BACKEND or cpu)\n"
              << "  --execution-mode overlap|serialized (default: overlap)\n"
              << "  --reference-conditioning speaker-only|icl (default: speaker-only)\n"
              << "  --threads N           talker worker override (default: automatic)\n"
              << "  --codec-threads N     codec worker override (default: automatic)\n"
              << "  --stream-frames N     streaming width 1, 2, 4, or 8 (default: 8)\n"
              << "  --max-audio-queue-bytes N maximum queued audio payload (default: 1048576)\n"
              << "  --websocket-idle-timeout-seconds N (default: 300, 0 disables)\n"
              << "  --generate-api-key   generate and print a random API key for this process\n"
              << "  --help                show this help\n";
}

unsigned parse_unsigned(const std::string & value, const char * option) {
    std::size_t parsed = 0;
    const auto result = std::stoul(value, &parsed);
    if (parsed != value.size() || result > std::numeric_limits<unsigned>::max())
        throw std::runtime_error(std::string("invalid value for ") + option);
    return static_cast<unsigned>(result);
}

std::string absolute_config_path(const std::string & value) {
    if (value.empty()) return {};
    return std::filesystem::absolute(value).lexically_normal().string();
}

std::string trim_config_value(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

void load_environment_file(const std::string & path) {
    std::ifstream input(path);
    if (!input) throw std::runtime_error("cannot open environment file: " + path);
    static const std::set<std::string> supported{
        "SURA_TALKER", "SURA_CODEC", "SURA_MODELS_DIR", "SURA_PERSONAS_DIR",
        "SURA_CACHE_DIR", "SURA_PERSONA_WAV", "SURA_PERSONA_ID", "SURA_HOST",
        "SURA_PORT", "SURA_BACKEND", "SURA_REFERENCE_CONDITIONING", "SURA_THREADS",
        "SURA_CODEC_THREADS", "SURA_STREAM_FRAMES", "SURA_MAX_AUDIO_QUEUE_BYTES",
        "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS", "SURA_API_KEY", "SURA_EXECUTION_MODE"};
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        line = trim_config_value(std::move(line));
        if (line.empty() || line[0] == '#') continue;
        if (line.compare(0, 7, "export ") == 0) line = trim_config_value(line.substr(7));
        const auto equals = line.find('=');
        if (equals == std::string::npos)
            throw std::runtime_error("invalid environment file line " + std::to_string(line_number));
        const auto key = trim_config_value(line.substr(0, equals));
        auto value = trim_config_value(line.substr(equals + 1));
        if (supported.find(key) == supported.end())
            throw std::runtime_error("unsupported environment variable in " + path + ": " + key);
        if (value.size() >= 2 && ((value.front() == '"' && value.back() == '"') ||
                                  (value.front() == '\'' && value.back() == '\'')))
            value = value.substr(1, value.size() - 2);
        if (std::getenv(key.c_str()) != nullptr) continue; // OS environment takes precedence.
#if defined(_WIN32)
        if (_putenv_s(key.c_str(), value.c_str()) != 0)
            throw std::runtime_error("could not set environment variable: " + key);
#else
        if (setenv(key.c_str(), value.c_str(), 0) != 0)
            throw std::runtime_error("could not set environment variable: " + key);
#endif
    }
}

std::string environment_value(const char * name, const std::string & fallback) {
    const char * value = std::getenv(name);
    return value == nullptr || *value == '\0' ? fallback : std::string(value);
}

sura_server::ServerConfig parse_args(int argc, char ** argv) {
    std::string env_file;
    bool explicit_env_file = false;
    bool help_requested = false;
    bool generate_api_key = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--help") help_requested = true;
        if (std::string(argv[i]) == "--generate-api-key") generate_api_key = true;
        if (std::string(argv[i]) == "--env-file") {
            if (i + 1 >= argc) throw std::runtime_error("missing value for --env-file");
            if (explicit_env_file) throw std::runtime_error("--env-file may be specified only once");
            env_file = argv[++i];
            explicit_env_file = true;
        }
    }
    if (!help_requested && !explicit_env_file) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(".env", ec) && !ec) env_file = ".env";
    }
    if (!help_requested && !env_file.empty()) load_environment_file(env_file);

    sura_server::ServerConfig config;
    config.api_key = environment_value("SURA_API_KEY", "");
    if (generate_api_key) {
        std::random_device random;
        static constexpr char hex[] = "0123456789abcdef";
        config.api_key.clear();
        std::uniform_int_distribution<unsigned> byte_distribution(0, 255);
        for (int i = 0; i < 32; ++i) {
            const auto byte = static_cast<unsigned char>(byte_distribution(random));
            config.api_key.push_back(hex[byte >> 4]);
            config.api_key.push_back(hex[byte & 15]);
        }
        if (setenv("SURA_API_KEY", config.api_key.c_str(), 1) != 0)
            throw std::runtime_error("could not set SURA_API_KEY for this process");
        std::cerr << "SURA_API_KEY=" << config.api_key << "\n";
    }
    config.runtime = sura_server::RuntimeConfig::from_environment();
    config.talker = environment_value("SURA_TALKER", config.talker);
    config.codec = environment_value("SURA_CODEC", config.codec);
    config.models_dir = environment_value("SURA_MODELS_DIR", config.models_dir);
    config.personas_dir = environment_value("SURA_PERSONAS_DIR", config.personas_dir);
    config.cache_dir = environment_value("SURA_CACHE_DIR", config.cache_dir);
    config.reference_wav = environment_value("SURA_PERSONA_WAV", config.reference_wav);
    config.persona_id = environment_value("SURA_PERSONA_ID", config.persona_id);
    config.bind_address = environment_value("SURA_HOST", config.bind_address);
    auto apply_unsigned = [](const char * name, const char * option, unsigned maximum,
                             unsigned fallback) {
        const char * raw = std::getenv(name);
        if (raw == nullptr || *raw == '\0') return fallback;
        const auto value = parse_unsigned(raw, option);
        if (value > maximum) throw std::runtime_error(std::string(option) + " is out of range");
        return value;
    };
    config.port = static_cast<unsigned short>(apply_unsigned("SURA_PORT", "SURA_PORT", 65535, config.port));
    if (config.port == 0) throw std::runtime_error("SURA_PORT must be 1..65535");
    config.cpu_threads = static_cast<int>(apply_unsigned("SURA_THREADS", "SURA_THREADS",
        static_cast<unsigned>(std::numeric_limits<int>::max()), config.cpu_threads));
    config.codec_threads = static_cast<int>(apply_unsigned("SURA_CODEC_THREADS", "SURA_CODEC_THREADS",
        static_cast<unsigned>(std::numeric_limits<int>::max()), config.codec_threads));
    config.stream_frames = static_cast<int>(apply_unsigned("SURA_STREAM_FRAMES", "SURA_STREAM_FRAMES", 8,
        config.stream_frames));
    const char * stream_frames_env = std::getenv("SURA_STREAM_FRAMES");
    if (stream_frames_env != nullptr && *stream_frames_env != '\0' && config.stream_frames != 1 &&
        config.stream_frames != 2 && config.stream_frames != 4 && config.stream_frames != 8)
        throw std::runtime_error("SURA_STREAM_FRAMES must be 1, 2, 4, or 8");
    config.max_queued_audio_bytes = apply_unsigned("SURA_MAX_AUDIO_QUEUE_BYTES",
        "SURA_MAX_AUDIO_QUEUE_BYTES", 64 * 1024 * 1024, config.max_queued_audio_bytes);
    if (config.max_queued_audio_bytes < 64 * 1024)
        throw std::runtime_error("SURA_MAX_AUDIO_QUEUE_BYTES must be between 65536 and 67108864");
    config.websocket_idle_timeout_seconds = apply_unsigned("SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS",
        "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS", 86400, config.websocket_idle_timeout_seconds);
    if (const auto backend = environment_value("SURA_BACKEND", ""); !backend.empty()) {
        if (backend == "cpu") config.runtime.backend = sura_server::Backend::cpu;
        else if (backend == "blas") config.runtime.backend = sura_server::Backend::blas;
        else throw std::runtime_error("SURA_BACKEND must be cpu or blas");
    }
    const auto conditioning = environment_value("SURA_REFERENCE_CONDITIONING", "speaker-only");
    if (conditioning == "speaker-only")
        config.runtime.reference_conditioning = sura_server::ReferenceConditioning::speaker_only;
    else if (conditioning == "icl")
        config.runtime.reference_conditioning = sura_server::ReferenceConditioning::icl;
    else throw std::runtime_error("SURA_REFERENCE_CONDITIONING must be speaker-only or icl");
    for (int i = 1; i < argc; ++i) {
        const std::string option = argv[i];
        if (option == "--help") {
            print_help();
            std::exit(0);
        }
        if (option == "--env-file") {
            ++i; // Loaded in the pre-pass so CLI options can override it.
            continue;
        }
        if (i + 1 >= argc) throw std::runtime_error("missing value for " + option);
        const std::string value = argv[++i];
        if (option == "--talker") config.talker = value;
        else if (option == "--codec") config.codec = value;
        else if (option == "--models-dir") config.models_dir = value;
        else if (option == "--personas-dir") config.personas_dir = value;
        else if (option == "--cache-dir") config.cache_dir = value;
        else if (option == "--persona-wav") config.reference_wav = value;
        else if (option == "--persona-id") config.persona_id = value;
        else if (option == "--host") config.bind_address = value;
        else if (option == "--port") {
            const auto port = parse_unsigned(value, "--port");
            if (port == 0 || port > 65535) throw std::runtime_error("--port must be 1..65535");
            config.port = static_cast<unsigned short>(port);
        } else if (option == "--threads" || option == "--codec-threads") {
            const auto count = parse_unsigned(value, option.c_str());
            if (count > static_cast<unsigned>(std::numeric_limits<int>::max()))
                throw std::runtime_error("worker count is too large");
            if (option == "--threads") config.cpu_threads = static_cast<int>(count);
            else config.codec_threads = static_cast<int>(count);
        }
        else if (option == "--stream-frames") {
            const auto width = parse_unsigned(value, "--stream-frames");
            if (width != 1 && width != 2 && width != 4 && width != 8)
                throw std::runtime_error("--stream-frames must be 1, 2, 4, or 8");
            config.stream_frames = static_cast<int>(width);
        } else if (option == "--max-audio-queue-bytes") {
            const auto bytes = parse_unsigned(value, "--max-audio-queue-bytes");
            if (bytes < 64 * 1024 || bytes > 64 * 1024 * 1024)
                throw std::runtime_error("--max-audio-queue-bytes must be between 65536 and 67108864");
            config.max_queued_audio_bytes = bytes;
        } else if (option == "--websocket-idle-timeout-seconds") {
            const auto seconds = parse_unsigned(value, "--websocket-idle-timeout-seconds");
            if (seconds > 86400)
                throw std::runtime_error("--websocket-idle-timeout-seconds must be between 0 and 86400");
            config.websocket_idle_timeout_seconds = seconds;
        } else if (option == "--backend") {
            if (value == "cpu") config.runtime.backend = sura_server::Backend::cpu;
            else if (value == "blas") config.runtime.backend = sura_server::Backend::blas;
            else throw std::runtime_error("--backend must be cpu or blas");
        } else if (option == "--execution-mode") {
            if (value == "overlap") config.runtime.execution_mode = sura_server::ExecutionMode::overlap;
            else if (value == "serialized") config.runtime.execution_mode = sura_server::ExecutionMode::serialized;
            else throw std::runtime_error("--execution-mode must be overlap or serialized");
        } else if (option == "--reference-conditioning") {
            if (value == "speaker-only")
                config.runtime.reference_conditioning = sura_server::ReferenceConditioning::speaker_only;
            else if (value == "icl")
                config.runtime.reference_conditioning = sura_server::ReferenceConditioning::icl;
            else throw std::runtime_error("--reference-conditioning must be speaker-only or icl");
        } else throw std::runtime_error("unknown option: " + option);
    }
    if (config.talker.empty() != config.codec.empty())
        throw std::runtime_error("--talker and --codec must be provided together");
    if (config.talker.empty()) sura_server::resolve_default_model_pair(config);
    if (config.persona_id.empty()) throw std::runtime_error("--persona-id must not be empty");
    return config;
}

} // namespace

int main(int argc, char ** argv) {
    try {
        auto config = parse_args(argc, argv);
        auto server = std::make_shared<sura_server::SharedServer>();
        server->default_persona_id = config.persona_id;
        server->max_queued_audio_bytes = config.max_queued_audio_bytes;
        server->websocket_idle_timeout_seconds = config.websocket_idle_timeout_seconds;
        server->api_key = config.api_key;
        server->listen_host = config.bind_address;
        server->listen_port = config.port;
        server->backend = config.runtime.backend == sura_server::Backend::blas ? "blas" : "cpu";
        server->reference_conditioning = config.runtime.reference_conditioning ==
            sura_server::ReferenceConditioning::icl ? "icl" : "speaker_only";
        server->execution_mode = config.runtime.execution_mode == sura_server::ExecutionMode::serialized
            ? "serialized" : "overlap";
        server->talker_threads = config.cpu_threads;
        server->codec_threads = config.codec_threads;
        server->stream_frames = config.stream_frames;
        server->cache_dir = config.cache_dir;
        server->reference_wav_override = config.reference_wav;
        server->models_search_directory = absolute_config_path(config.models_dir);
        server->talker_path = absolute_config_path(config.talker);
        server->codec_path = absolute_config_path(config.codec);
        std::filesystem::path persona_root(config.personas_dir);
        std::error_code persona_ec;
        if (!std::filesystem::is_directory(persona_root, persona_ec) &&
            config.personas_dir == "/app/personas") {
            persona_root = "personas";
            if (!std::filesystem::is_directory(persona_root, persona_ec)) persona_root = "../personas";
        }
        server->personas_directory = absolute_config_path(persona_root.string());
        try {
            if (config.talker.empty() || config.codec.empty())
                throw std::runtime_error("no local compatible model pair found; run the explicit model setup command");
            auto assets = sura_server::discover_persona_assets(persona_root, config.persona_id,
                                                               config.reference_wav);
            server->personas = std::move(assets.personas);
            server->emotion_catalog = std::move(assets.emotion_catalog);
            server->runtime.initialize(config.runtime, config.talker, config.codec,
                                       config.cpu_threads, config.stream_frames, config.codec_threads);
            for (auto & persona : server->personas) {
                for (auto & profile : persona.second) {
                    auto & voice = *profile.second;
                    const auto codebooks = server->runtime.num_codebooks();
                    const auto key = sura_server::conditioning_key(voice.wav_path, config.talker, config.codec,
                        server->runtime.version(), codebooks);
                    bool cache_hit = false;
                    try { cache_hit = sura_server::load_conditioning_cache(
                        config.cache_dir, key, codebooks, voice.conditioning); }
                    catch (...) { cache_hit = false; }
                    if (!cache_hit) {
                        std::string extraction_error;
                        if (!server->runtime.extract_voice_conditioning(voice.audio, voice.conditioning,
                                                                        extraction_error))
                            throw std::runtime_error("persona conditioning failed: " + extraction_error);
                        try { sura_server::save_conditioning_cache(config.cache_dir, key,
                            persona.first, profile.first, voice.wav_path, voice.conditioning); }
                        catch (const std::exception &) {
                            std::cerr << "sura-server conditioning cache write failed; continuing without persistence\n";
                        }
                    }
                    voice.audio.clear();
                    voice.audio.shrink_to_fit();
                    std::cerr << "sura-server conditioning cache " << (cache_hit ? "hit" : "miss") << '\n';
                }
            }
            server->ready = server->runtime.ready();
            if (!server->ready) server->startup_error = "native runtime did not become ready";
        } catch (const std::exception & exception) {
            (void) exception;
            server->startup_error = "configured model or reference audio is unavailable or invalid";
            std::cerr << "sura-server not_ready code=model_unavailable\n";
        }

        net::io_context ioc(2);
        const auto address = net::ip::make_address(config.bind_address);
        tcp::acceptor acceptor(ioc, {address, config.port});
        acceptor.non_blocking(true);
        auto work_guard = net::make_work_guard(ioc);
        std::vector<std::weak_ptr<sura_server::Session>> sessions;
        std::vector<std::thread> io_threads;
        io_threads.emplace_back([&ioc] { ioc.run(); });
        io_threads.emplace_back([&ioc] { ioc.run(); });
        std::signal(SIGINT, sura_server::request_stop);
        std::signal(SIGTERM, sura_server::request_stop);
        std::cerr << "sura-server " << (server->ready ? "ready" : "not_ready")
                  << " protocol=1 listen=" << address.to_string() << ':' << config.port
                  << " websocket=/v1/tts catalog=/v1/catalog backend="
                  << (config.runtime.backend == sura_server::Backend::blas ? "blas" : "cpu")
                  << " reference_conditioning=" << server->reference_conditioning << '\n';

        while (!sura_server::stop_requested &&
               !sura_server::restart_requested.load(std::memory_order_relaxed)) {
            beast::error_code ec;
            tcp::socket socket(ioc);
            acceptor.accept(socket, ec);
            if (ec == net::error::would_block || ec == net::error::try_again) {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
                continue;
            }
            if (ec) throw beast::system_error(ec);
            if (server->connections.load(std::memory_order_relaxed) >= sura_server::kMaxConnections) {
                socket.shutdown(tcp::socket::shutdown_both, ec);
                socket.close(ec);
                continue;
            }
            socket.set_option(net::socket_base::send_buffer_size(sura_server::kSocketSendBufferBytes), ec);
            if (ec) {
                socket.close(ec);
                continue;
            }
            server->connections.fetch_add(1, std::memory_order_relaxed);
            auto session = std::make_shared<sura_server::Session>(std::move(socket), server, ioc);
            sessions.push_back(session);
            session->start();
            if (sessions.size() > 128) {
                sessions.erase(std::remove_if(sessions.begin(), sessions.end(),
                    [](const auto & weak) { return weak.expired(); }), sessions.end());
            }
        }
        const bool restart = sura_server::restart_requested.load(std::memory_order_relaxed);
        if (restart) std::this_thread::sleep_for(std::chrono::milliseconds(250));
        acceptor.close();
        for (auto & weak : sessions) if (auto session = weak.lock()) session->shutdown();
        while (server->connections.load(std::memory_order_relaxed) != 0 ||
               server->active_workers.load(std::memory_order_relaxed) != 0) {
            std::this_thread::sleep_for(std::chrono::milliseconds(20));
        }
        work_guard.reset();
        ioc.stop();
        for (auto & thread : io_threads) thread.join();
        if (restart) {
            std::cerr << "sura-server restarting with current configuration\n";
            std::vector<std::string> arguments;
            for (int i = 0; i < argc; ++i) arguments.emplace_back(argv[i]);
            {
                std::lock_guard<std::mutex> lock(sura_server::restart_args_mutex);
                arguments.insert(arguments.end(), sura_server::restart_args.begin(),
                                 sura_server::restart_args.end());
            }
            std::vector<char *> raw_arguments;
            for (auto & argument : arguments) raw_arguments.push_back(argument.data());
            raw_arguments.push_back(nullptr);
            execv("/proc/self/exe", raw_arguments.data());
            std::cerr << "sura-server restart failed: execv returned\n";
            return 3;
        }
        return 0;
    } catch (const std::exception & exception) {
        std::cerr << "sura-server startup error: " << exception.what() << '\n';
        return 2;
    }
}

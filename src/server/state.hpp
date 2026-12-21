#pragma once

#include "config/config.hpp"
#include "persona/catalog.hpp"
#include "sura-server/protocol_core.hpp"
#include <atomic>
#include <chrono>
#include <mutex>
#include <optional>
#include <thread>

namespace sura_server {

constexpr std::size_t kMaxConnections = 32;
constexpr std::size_t kMaxMessageBytes = 64 * 1024;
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

inline std::atomic<bool> restart_requested{false};
inline std::mutex restart_args_mutex;
inline std::vector<std::string> restart_args;

// Shared by all sessions. Model operations require the admission gate.
// Publish complete persona maps under assets_mutex. Workers retain shared profiles.
struct SharedServer {
    NativeRuntime runtime;
    PersonaMap personas;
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
    std::int64_t default_seed = -1;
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
        if (cache_refresh_thread.joinable())
            cache_refresh_thread.join();
    }
};

} // namespace sura_server

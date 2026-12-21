#pragma once

#include "sura-server/runtime.hpp"
#include <cstddef>
#include <map>
#include <string>

namespace sura_server {

constexpr std::size_t kDefaultMaxQueuedAudioBytes = 1024 * 1024;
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

void persist_runtime_settings(const std::map<std::string, std::string> & updates);
std::string absolute_config_path(const std::string & value);
ServerConfig parse_args(int argc, char ** argv);

} // namespace sura_server

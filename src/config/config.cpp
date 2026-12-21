#include "config/config.hpp"
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <random>
#include <set>
#include <stdexcept>
#include <sys/stat.h>
#include <vector>

namespace sura_server {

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
        if (!written.count(key))
            lines.push_back(key + "=" + value);
    const std::string temporary = ".env.restart-tmp";
    {
        std::ofstream output(temporary, std::ios::trunc);
        if (!output)
            throw std::runtime_error("cannot create temporary .env file");
        for (const auto & entry : lines)
            output << entry << '\n';
        output.flush();
        if (!output)
            throw std::runtime_error("cannot write temporary .env file");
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

namespace {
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

unsigned parse_unsigned(const std::string & value, const char *option) {
    std::size_t parsed = 0;
    const auto result = std::stoul(value, &parsed);
    if (parsed != value.size() || result > std::numeric_limits<unsigned>::max())
        throw std::runtime_error(std::string("invalid value for ") + option);
    return static_cast<unsigned>(result);
}

std::string trim_config_value(std::string value) {
    const auto first = value.find_first_not_of(" \t\r\n");
    if (first == std::string::npos)
        return {};
    const auto last = value.find_last_not_of(" \t\r\n");
    return value.substr(first, last - first + 1);
}

void load_environment_file(const std::string & path) {
    std::ifstream input(path);
    if (!input)
        throw std::runtime_error("cannot open environment file: " + path);
    static const std::set<std::string> supported{"SURA_TALKER",
                                                 "SURA_CODEC",
                                                 "SURA_MODELS_DIR",
                                                 "SURA_PERSONAS_DIR",
                                                 "SURA_CACHE_DIR",
                                                 "SURA_PERSONA_WAV",
                                                 "SURA_PERSONA_ID",
                                                 "SURA_HOST",
                                                 "SURA_PORT",
                                                 "SURA_BACKEND",
                                                 "SURA_REFERENCE_CONDITIONING",
                                                 "SURA_THREADS",
                                                 "SURA_CODEC_THREADS",
                                                 "SURA_STREAM_FRAMES",
                                                 "SURA_SEED",
                                                 "SURA_MAX_AUDIO_QUEUE_BYTES",
                                                 "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS",
                                                 "SURA_API_KEY",
                                                 "SURA_EXECUTION_MODE"};
    std::string line;
    std::size_t line_number = 0;
    while (std::getline(input, line)) {
        ++line_number;
        line = trim_config_value(std::move(line));
        if (line.empty() || line[0] == '#')
            continue;
        if (line.compare(0, 7, "export ") == 0)
            line = trim_config_value(line.substr(7));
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
        if (std::getenv(key.c_str()) != nullptr)
            continue; // OS environment takes precedence.
#if defined(_WIN32)
        if (_putenv_s(key.c_str(), value.c_str()) != 0)
            throw std::runtime_error("could not set environment variable: " + key);
#else
        if (setenv(key.c_str(), value.c_str(), 0) != 0)
            throw std::runtime_error("could not set environment variable: " + key);
#endif
    }
}

std::string environment_value(const char *name, const std::string & fallback) {
    const char *value = std::getenv(name);
    return value == nullptr || *value == '\0' ? fallback : std::string(value);
}

} // namespace

std::string absolute_config_path(const std::string & value) {
    if (value.empty())
        return {};
    return std::filesystem::absolute(value).lexically_normal().string();
}

ServerConfig parse_args(int argc, char **argv) {
    std::string env_file;
    bool explicit_env_file = false;
    bool help_requested = false;
    bool generate_api_key = false;
    for (int i = 1; i < argc; ++i) {
        if (std::string(argv[i]) == "--help")
            help_requested = true;
        if (std::string(argv[i]) == "--generate-api-key")
            generate_api_key = true;
        if (std::string(argv[i]) == "--env-file") {
            if (i + 1 >= argc)
                throw std::runtime_error("missing value for --env-file");
            if (explicit_env_file)
                throw std::runtime_error("--env-file may be specified only once");
            env_file = argv[++i];
            explicit_env_file = true;
        }
    }
    if (!help_requested && !explicit_env_file) {
        std::error_code ec;
        if (std::filesystem::is_regular_file(".env", ec) && !ec)
            env_file = ".env";
    }
    if (!help_requested && !env_file.empty())
        load_environment_file(env_file);

    ServerConfig config;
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
    config.runtime = RuntimeConfig::from_environment();
    config.talker = environment_value("SURA_TALKER", config.talker);
    config.codec = environment_value("SURA_CODEC", config.codec);
    config.models_dir = environment_value("SURA_MODELS_DIR", config.models_dir);
    config.personas_dir = environment_value("SURA_PERSONAS_DIR", config.personas_dir);
    config.cache_dir = environment_value("SURA_CACHE_DIR", config.cache_dir);
    config.reference_wav = environment_value("SURA_PERSONA_WAV", config.reference_wav);
    config.persona_id = environment_value("SURA_PERSONA_ID", config.persona_id);
    config.bind_address = environment_value("SURA_HOST", config.bind_address);
    auto apply_unsigned = [](const char *name, const char *option, unsigned maximum, unsigned fallback) {
        const char *raw = std::getenv(name);
        if (raw == nullptr || *raw == '\0')
            return fallback;
        const auto value = parse_unsigned(raw, option);
        if (value > maximum)
            throw std::runtime_error(std::string(option) + " is out of range");
        return value;
    };
    config.port = static_cast<unsigned short>(apply_unsigned("SURA_PORT", "SURA_PORT", 65535, config.port));
    if (config.port == 0)
        throw std::runtime_error("SURA_PORT must be 1..65535");
    config.cpu_threads = static_cast<int>(
        apply_unsigned("SURA_THREADS", "SURA_THREADS", static_cast<unsigned>(std::numeric_limits<int>::max()),
                       config.cpu_threads));
    config.codec_threads = static_cast<int>(
        apply_unsigned("SURA_CODEC_THREADS", "SURA_CODEC_THREADS",
                       static_cast<unsigned>(std::numeric_limits<int>::max()), config.codec_threads));
    if (const char *raw = std::getenv("SURA_SEED"); raw && *raw) {
        const auto *end = raw + std::char_traits<char>::length(raw);
        const auto result = std::from_chars(raw, end, config.default_seed);
        if (result.ec != std::errc{} || result.ptr != end || config.default_seed < -1)
            throw std::runtime_error("SURA_SEED must be -1 or a nonnegative signed 64-bit integer");
    }
    config.stream_frames =
        static_cast<int>(apply_unsigned("SURA_STREAM_FRAMES", "SURA_STREAM_FRAMES", 8, config.stream_frames));
    const char *stream_frames_env = std::getenv("SURA_STREAM_FRAMES");
    if (stream_frames_env != nullptr && *stream_frames_env != '\0' && config.stream_frames != 1 &&
        config.stream_frames != 2 && config.stream_frames != 4 && config.stream_frames != 8)
        throw std::runtime_error("SURA_STREAM_FRAMES must be 1, 2, 4, or 8");
    config.max_queued_audio_bytes = apply_unsigned("SURA_MAX_AUDIO_QUEUE_BYTES", "SURA_MAX_AUDIO_QUEUE_BYTES",
                                                   64 * 1024 * 1024, config.max_queued_audio_bytes);
    if (config.max_queued_audio_bytes < 64 * 1024)
        throw std::runtime_error("SURA_MAX_AUDIO_QUEUE_BYTES must be between 65536 and 67108864");
    config.websocket_idle_timeout_seconds =
        apply_unsigned("SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS", "SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS", 86400,
                       config.websocket_idle_timeout_seconds);
    if (const auto backend = environment_value("SURA_BACKEND", ""); !backend.empty()) {
        if (backend == "cpu")
            config.runtime.backend = Backend::cpu;
        else if (backend == "blas")
            config.runtime.backend = Backend::blas;
        else
            throw std::runtime_error("SURA_BACKEND must be cpu or blas");
    }
    const auto conditioning = environment_value("SURA_REFERENCE_CONDITIONING", "speaker-only");
    if (conditioning == "speaker-only")
        config.runtime.reference_conditioning = ReferenceConditioning::speaker_only;
    else if (conditioning == "icl")
        config.runtime.reference_conditioning = ReferenceConditioning::icl;
    else
        throw std::runtime_error("SURA_REFERENCE_CONDITIONING must be speaker-only or icl");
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
        if (i + 1 >= argc)
            throw std::runtime_error("missing value for " + option);
        const std::string value = argv[++i];
        if (option == "--talker")
            config.talker = value;
        else if (option == "--codec")
            config.codec = value;
        else if (option == "--models-dir")
            config.models_dir = value;
        else if (option == "--personas-dir")
            config.personas_dir = value;
        else if (option == "--cache-dir")
            config.cache_dir = value;
        else if (option == "--persona-wav")
            config.reference_wav = value;
        else if (option == "--persona-id")
            config.persona_id = value;
        else if (option == "--host")
            config.bind_address = value;
        else if (option == "--port") {
            const auto port = parse_unsigned(value, "--port");
            if (port == 0 || port > 65535)
                throw std::runtime_error("--port must be 1..65535");
            config.port = static_cast<unsigned short>(port);
        } else if (option == "--threads" || option == "--codec-threads") {
            const auto count = parse_unsigned(value, option.c_str());
            if (count > static_cast<unsigned>(std::numeric_limits<int>::max()))
                throw std::runtime_error("worker count is too large");
            if (option == "--threads")
                config.cpu_threads = static_cast<int>(count);
            else
                config.codec_threads = static_cast<int>(count);
        } else if (option == "--stream-frames") {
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
            if (value == "cpu")
                config.runtime.backend = Backend::cpu;
            else if (value == "blas")
                config.runtime.backend = Backend::blas;
            else
                throw std::runtime_error("--backend must be cpu or blas");
        } else if (option == "--execution-mode") {
            if (value == "overlap")
                config.runtime.execution_mode = ExecutionMode::overlap;
            else if (value == "serialized")
                config.runtime.execution_mode = ExecutionMode::serialized;
            else
                throw std::runtime_error("--execution-mode must be overlap or serialized");
        } else if (option == "--reference-conditioning") {
            if (value == "speaker-only")
                config.runtime.reference_conditioning = ReferenceConditioning::speaker_only;
            else if (value == "icl")
                config.runtime.reference_conditioning = ReferenceConditioning::icl;
            else
                throw std::runtime_error("--reference-conditioning must be speaker-only or icl");
        } else
            throw std::runtime_error("unknown option: " + option);
    }
    if (config.talker.empty() != config.codec.empty())
        throw std::runtime_error("--talker and --codec must be provided together");
    if (config.talker.empty())
        resolve_default_model_pair(config);
    if (config.persona_id.empty())
        throw std::runtime_error("--persona-id must not be empty");
    return config;
}

} // namespace sura_server

#include "sura-server/runtime.hpp"

#include "qwen.h"

#include <cstdlib>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace sura_server {
namespace {

std::mutex & initialization_mutex() {
    static std::mutex mutex;
    return mutex;
}

class BackendEnvironment {
public:
    explicit BackendEnvironment(Backend backend) {
        const char * old_value = std::getenv("GGML_BACKEND");
        had_old_value_ = old_value != nullptr;
        if (had_old_value_) {
            old_value_ = old_value;
        }

        const char * selected = backend == Backend::blas ? "BLAS" : "CPU";
#if defined(_WIN32)
        if (_putenv_s("GGML_BACKEND", selected) != 0) {
            throw std::runtime_error("could not set GGML_BACKEND for qwentts.cpp initialization");
        }
#else
        if (setenv("GGML_BACKEND", selected, 1) != 0) {
            throw std::runtime_error("could not set GGML_BACKEND for qwentts.cpp initialization");
        }
#endif
    }

    ~BackendEnvironment() {
#if defined(_WIN32)
        _putenv_s("GGML_BACKEND", had_old_value_ ? old_value_.c_str() : "");
#else
        if (had_old_value_) {
            setenv("GGML_BACKEND", old_value_.c_str(), 1);
        } else {
            unsetenv("GGML_BACKEND");
        }
#endif
    }

    BackendEnvironment(const BackendEnvironment &) = delete;
    BackendEnvironment & operator=(const BackendEnvironment &) = delete;

private:
    bool had_old_value_ = false;
    std::string old_value_;
};

} // namespace

RuntimeConfig RuntimeConfig::from_environment() {
    RuntimeConfig config;
    const char * value = std::getenv("SURA_BACKEND");
    if (value == nullptr || *value == '\0' || std::string(value) == "cpu") {
        config.backend = Backend::cpu;
    } else if (std::string(value) == "blas") {
        config.backend = Backend::blas;
    } else {
        throw std::invalid_argument("SURA_BACKEND must be 'cpu' or 'blas'");
    }
    return config;
}

NativeRuntime::~NativeRuntime() {
    qt_free(context_);
}

NativeRuntime::NativeRuntime(NativeRuntime && other) noexcept
    : context_(std::exchange(other.context_, nullptr)) {}

NativeRuntime & NativeRuntime::operator=(NativeRuntime && other) noexcept {
    if (this != &other) {
        qt_free(context_);
        context_ = std::exchange(other.context_, nullptr);
    }
    return *this;
}

void NativeRuntime::initialize(const RuntimeConfig & config,
                               const std::string & talker_path,
                               const std::string & codec_path,
                               int cpu_threads,
                               int stream_frames,
                               int codec_threads) {
    if (context_ != nullptr) {
        throw std::logic_error("native runtime is already initialized");
    }
    if (talker_path.empty() || codec_path.empty()) {
        throw std::invalid_argument("talker and codec model paths must not be empty");
    }
    if (cpu_threads < 0) {
        throw std::invalid_argument("cpu_threads must be zero (automatic) or positive");
    }
    if (stream_frames != 0 && stream_frames != 1 && stream_frames != 2 && stream_frames != 4 && stream_frames != 8) {
        throw std::invalid_argument("stream_frames must be zero (automatic) or one of 1, 2, 4, 8");
    }
    if (codec_threads < 0) {
        throw std::invalid_argument("codec_threads must be zero (inherit) or positive");
    }

    std::lock_guard<std::mutex> lock(initialization_mutex());
    BackendEnvironment backend_environment(config.backend);

    qt_init_params params;
    qt_init_default_params(&params);
    params.talker_path = talker_path.c_str();
    params.codec_path = codec_path.c_str();
    params.cpu_threads = cpu_threads;
    params.cpu_stream_frames = stream_frames;
    params.cpu_codec_threads = codec_threads;

    context_ = qt_init(&params);
    if (context_ == nullptr) {
        const char * error = qt_last_error();
        throw std::runtime_error(error != nullptr && *error != '\0'
                                     ? error
                                     : "qwentts.cpp initialization failed");
    }
}

bool NativeRuntime::ready() const noexcept {
    return context_ != nullptr;
}

} // namespace sura_server

// Adapts the pinned qwentts C API for server initialization, voice conditioning, and streamed synthesis.
#include "sura-server/runtime.hpp"

#include "qwen.h"

#include <cstdlib>
#include <exception>
#include <mutex>
#include <stdexcept>
#include <utility>

namespace sura_server {
namespace {

std::mutex & initialization_mutex() {
    static std::mutex mutex;
    return mutex;
}

bool should_cancel(void * user_data) {
    return static_cast<const std::atomic<bool> *>(user_data)->load(std::memory_order_relaxed);
}

struct AudioCallbackContext {
    const std::atomic<bool> * cancel;
    const std::function<bool(const float *, int)> * callback;
    bool failed = false;
};

bool forward_audio(const float * samples, int n_samples, void * user_data) {
    auto * context = static_cast<AudioCallbackContext *>(user_data);
    if (context->cancel->load(std::memory_order_relaxed)) return false;
    try {
        return (*context->callback)(samples, n_samples);
    } catch (...) {
        context->failed = true;
        return false;
    }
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

class CodecExecutionEnvironment {
public:
    explicit CodecExecutionEnvironment(ExecutionMode mode) {
        const char * old_value = std::getenv("QWEN_CODEC_SYNC");
        had_old_value_ = old_value != nullptr;
        if (had_old_value_) old_value_ = old_value;
        const char * value = mode == ExecutionMode::serialized ? "1" : "0";
#if defined(_WIN32)
        if (_putenv_s("QWEN_CODEC_SYNC", value) != 0)
            throw std::runtime_error("could not set QWEN_CODEC_SYNC for qwentts.cpp initialization");
#else
        if (setenv("QWEN_CODEC_SYNC", value, 1) != 0)
            throw std::runtime_error("could not set QWEN_CODEC_SYNC for qwentts.cpp initialization");
#endif
    }
    ~CodecExecutionEnvironment() {
#if defined(_WIN32)
        _putenv_s("QWEN_CODEC_SYNC", had_old_value_ ? old_value_.c_str() : "");
#else
        if (had_old_value_) setenv("QWEN_CODEC_SYNC", old_value_.c_str(), 1);
        else unsetenv("QWEN_CODEC_SYNC");
#endif
    }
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
    const char * execution = std::getenv("SURA_EXECUTION_MODE");
    if (execution == nullptr || *execution == '\0' || std::string(execution) == "overlap")
        config.execution_mode = ExecutionMode::overlap;
    else if (std::string(execution) == "serialized")
        config.execution_mode = ExecutionMode::serialized;
    else throw std::invalid_argument("SURA_EXECUTION_MODE must be 'overlap' or 'serialized'");
    return config;
}

NativeRuntime::~NativeRuntime() {
    qt_free(context_);
}

NativeRuntime::NativeRuntime(NativeRuntime && other) noexcept
    : context_(std::exchange(other.context_, nullptr)),
      reference_conditioning_(other.reference_conditioning_) {}

NativeRuntime & NativeRuntime::operator=(NativeRuntime && other) noexcept {
    if (this != &other) {
        qt_free(context_);
        context_ = std::exchange(other.context_, nullptr);
        reference_conditioning_ = other.reference_conditioning_;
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
    CodecExecutionEnvironment execution_environment(config.execution_mode);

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
    reference_conditioning_ = config.reference_conditioning;
}

bool NativeRuntime::ready() const noexcept {
    return context_ != nullptr;
}

int NativeRuntime::num_codebooks() const noexcept {
    return context_ ? qt_num_codebooks(context_) : 0;
}

std::string NativeRuntime::version() const {
    const auto * value = qt_version();
    return value ? value : "unknown";
}

bool NativeRuntime::extract_voice_conditioning(const std::vector<float> & reference_audio_24k,
                                               VoiceConditioning & conditioning,
                                               std::string & error) {
    if (!context_ || reference_audio_24k.empty()) {
        error = "native runtime and reference audio are required";
        return false;
    }
    qt_voice_ref native{};
    const auto status = qt_extract_voice_ref(context_, reference_audio_24k.data(),
                                             static_cast<int>(reference_audio_24k.size()), &native);
    if (status != QT_STATUS_OK) {
        const char * native_error = qt_last_error();
        error = native_error && *native_error ? native_error : "voice reference extraction failed";
        qt_voice_ref_free(&native);
        return false;
    }
    conditioning.speaker_embedding.assign(native.ref_spk_emb,
                                           native.ref_spk_emb + native.ref_spk_dim);
    const auto code_count = static_cast<std::size_t>(native.num_codebooks) * native.ref_T;
    conditioning.codes.assign(native.ref_codes, native.ref_codes + code_count);
    conditioning.codebooks = native.num_codebooks;
    conditioning.frames = native.ref_T;
    qt_voice_ref_free(&native);
    return true;
}

int NativeRuntime::synthesize_stream(const std::string & text,
                                     const VoiceConditioning & conditioning,
                                     const std::string & reference_transcript,
                                     const std::atomic<bool> & cancel_requested,
                                     const std::function<bool(const float *, int)> & on_audio,
                                     std::string & error) {
    if (context_ == nullptr) {
        error = "native runtime is not initialized";
        return QT_STATUS_INVALID_PARAMS;
    }
    if (text.empty() || conditioning.speaker_embedding.empty() || !on_audio) {
        error = "text, voice conditioning, and audio callback are required";
        return QT_STATUS_INVALID_PARAMS;
    }

    qt_tts_params params;
    qt_tts_default_params(&params);
    params.text = text.c_str();
    params.ref_spk_emb = conditioning.speaker_embedding.data();
    params.ref_spk_dim = static_cast<int>(conditioning.speaker_embedding.size());
    // Speaker-only mode deliberately avoids adding profile transcript words
    // to the prompt. ICL mode uses the matched RVQ codes and transcript.
    const bool use_icl = reference_conditioning_ == ReferenceConditioning::icl &&
                         !reference_transcript.empty() && !conditioning.codes.empty();
    if (use_icl) {
        params.ref_codes = conditioning.codes.data();
        params.ref_T = conditioning.frames;
    }
    params.ref_text = use_icl ? reference_transcript.c_str() : nullptr;
    params.cancel = should_cancel;
    params.cancel_user_data = const_cast<std::atomic<bool> *>(&cancel_requested);
    AudioCallbackContext callback_context{&cancel_requested, &on_audio};
    params.on_chunk = forward_audio;
    params.on_chunk_user_data = &callback_context;

    qt_audio output{};
    const auto status = qt_synthesize(context_, &params, &output);
    qt_audio_free(&output);
    if (status != QT_STATUS_OK) {
        const char * native_error = qt_last_error();
        error = callback_context.failed
                    ? "audio callback failed"
                    : (native_error != nullptr && *native_error != '\0' ? native_error : "synthesis failed");
    }
    return status;
}

} // namespace sura_server

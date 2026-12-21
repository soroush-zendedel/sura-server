#pragma once

// Public adapter interface for qwentts model setup, profile conditioning, and audio generation.

#include <string>
#include <atomic>
#include <functional>
#include <vector>
#include <cstdint>

struct qt_context;

namespace sura_server {

enum class Backend {
    cpu,
    blas,
};

enum class ReferenceConditioning {
    speaker_only,
    icl,
};

enum class ExecutionMode { overlap, serialized };

struct RuntimeConfig {
    Backend backend = Backend::cpu;
    ReferenceConditioning reference_conditioning = ReferenceConditioning::speaker_only;
    ExecutionMode execution_mode = ExecutionMode::overlap;

    // Reads SURA_BACKEND. An unset or empty value selects CPU. Reference
    // conditioning defaults to speaker-only so profile transcripts are not
    // added to the generation prompt unless ICL is explicitly selected.
    static RuntimeConfig from_environment();
};

struct VoiceConditioning {
    std::vector<float> speaker_embedding;
    std::vector<std::int32_t> codes;
    int codebooks = 0;
    int frames = 0;
};

// Owns one qwentts.cpp model context. Backend selection is process-global in
// the pinned engine, so initialize contexts serially and select it at startup.
class NativeRuntime {
public:
    NativeRuntime() = default;
    ~NativeRuntime();

    NativeRuntime(const NativeRuntime &) = delete;
    NativeRuntime & operator=(const NativeRuntime &) = delete;
    NativeRuntime(NativeRuntime && other) noexcept;
    NativeRuntime & operator=(NativeRuntime && other) noexcept;

    // Initializes qwentts.cpp using the selected backend and restores the
    // caller's GGML_BACKEND environment value after native initialization.
    void initialize(const RuntimeConfig & config,
                    const std::string & talker_path,
                    const std::string & codec_path,
                    int cpu_threads = 0,
                    int stream_frames = 0,
                    int codec_threads = 0);

    bool ready() const noexcept;
    int num_codebooks() const noexcept;
    std::string version() const;

    bool extract_voice_conditioning(const std::vector<float> & reference_audio_24k,
                                    VoiceConditioning & conditioning,
                                    std::string & error);

    // Runs one complete text segment and forwards decoded 24 kHz mono float
    // PCM chunks. The engine is blocking; call this from an inference worker.
    int synthesize_stream(const std::string & text,
                          const VoiceConditioning & conditioning,
                          const std::string & reference_transcript,
                          const std::atomic<bool> & cancel_requested,
                          const std::function<bool(const float *, int)> & on_audio,
                          std::string & error);

private:
    qt_context * context_ = nullptr;
    ReferenceConditioning reference_conditioning_ = ReferenceConditioning::speaker_only;
};

} // namespace sura_server

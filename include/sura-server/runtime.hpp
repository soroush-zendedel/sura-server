#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

struct qt_context;

/// Native inference and transport-independent turn control.
namespace sura_server {

/// Select CPU kernels or the configured CPU BLAS provider.
enum class Backend {
    cpu,
    blas,
};

/// Select whether a matched reference transcript and codes can enter the prompt.
enum class ReferenceConditioning {
    speaker_only,
    icl,
};

/// Schedule talker and codec work independently of the backend choice.
enum class ExecutionMode { overlap, serialized };

/// Startup options for a single model context.
struct RuntimeConfig {
    /// CPU is the runtime default even in a BLAS-enabled build.
    Backend backend = Backend::cpu;
    /// Speaker-only mode omits the transcript.
    ReferenceConditioning reference_conditioning = ReferenceConditioning::speaker_only;
    /// Overlap permits concurrent talker and codec work.
    ExecutionMode execution_mode = ExecutionMode::overlap;

    /// Read SURA_BACKEND and SURA_EXECUTION_MODE. The server applies other options separately.
    /// @throws std::invalid_argument for unsupported values.
    static RuntimeConfig from_environment();
};

/// Owned copies of one profile’s native reference data. Publish only after extraction succeeds.
struct VoiceConditioning {
    /// Speaker embedding passed to every synthesis call.
    std::vector<float> speaker_embedding;
    /// Flattened reference codes for in-context learning.
    std::vector<std::int32_t> codes;
    /// Number of codebooks per reference frame.
    int codebooks = 0;
    /// Number of reference frames.
    int frames = 0;
};

/// Exclusive owner of one native model context.
/// Serialize extraction, synthesis and destruction externally. Initialization changes process-wide
/// environment variables temporarily. Complete it before serving concurrent requests.
class NativeRuntime {
  public:
    /// Construct without loading weights.
    NativeRuntime() = default;
    /// Free the native context after all callbacks have returned.
    ~NativeRuntime();

    /// Copying would duplicate ownership.
    NativeRuntime(const NativeRuntime &) = delete;
    /// Copy assignment is disabled.
    NativeRuntime & operator=(const NativeRuntime &) = delete;
    /// Transfer ownership, leaving the source uninitialized.
    NativeRuntime(NativeRuntime && other) noexcept;
    /// Release the old context and take ownership of the source.
    NativeRuntime & operator=(NativeRuntime && other) noexcept;

    /// Load one local model pair. Zero thread counts and stream width select engine defaults.
    /// @throws std::logic_error if already initialized.
    /// @throws std::invalid_argument for missing paths or invalid worker counts or width.
    /// @throws std::runtime_error if native initialization fails.
    void initialize(const RuntimeConfig & config, const std::string & talker_path,
                    const std::string & codec_path, int cpu_threads = 0, int stream_frames = 0,
                    int codec_threads = 0);

    /// Whether this object owns an initialized context.
    bool ready() const noexcept;
    /// Expected codebook count, or zero before initialization.
    int num_codebooks() const noexcept;
    /// Engine version string used in conditioning cache keys.
    std::string version() const;

    /// Extract conditioning from 24 kHz mono float samples. Requires exclusive context access.
    /// @return True on success. On failure inspect error and discard the output.
    bool extract_voice_conditioning(const std::vector<float> & reference_audio_24k,
                                    VoiceConditioning & conditioning, std::string & error);

    /// Run one segment synchronously on the inference worker.
    /// A seed of -1 requests fresh randomness for this segment.
    /// Keep all arguments alive until return. The callback borrows 24 kHz mono float PCM only for the
    /// duration of each invocation. Copy or encode before posting data to another thread. Returning false
    /// requests a stop. A cancellation request alone does not fence queued or in-flight socket writes.
    /// @return Native status code. Zero indicates success. Inspect error on failure.
    int synthesize_stream(const std::string & text, const VoiceConditioning & conditioning,
                          const std::string & reference_transcript,
                          const std::atomic<bool> & cancel_requested,
                          const std::function<bool(const float *, int)> & on_audio, std::string & error,
                          std::int64_t seed = -1);

  private:
    qt_context *context_ = nullptr;
    ReferenceConditioning reference_conditioning_ = ReferenceConditioning::speaker_only;
};

} // namespace sura_server

#pragma once

#include <string>

struct qt_context;

namespace sura_server {

enum class Backend {
    cpu,
    blas,
};

struct RuntimeConfig {
    Backend backend = Backend::cpu;

    // Reads SURA_BACKEND. An unset or empty value selects CPU.
    static RuntimeConfig from_environment();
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

private:
    qt_context * context_ = nullptr;
};

} // namespace sura_server

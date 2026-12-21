#include "check.hpp"
#include "sura-server/runtime.hpp"

#include <cstdlib>

using namespace sura_server;

int main() {
    CHECK(setenv("SURA_BACKEND", "cpu", 1) == 0);
    CHECK(setenv("SURA_EXECUTION_MODE", "serialized", 1) == 0);
    auto config = RuntimeConfig::from_environment();
    CHECK(config.backend == Backend::cpu);
    CHECK(config.execution_mode == ExecutionMode::serialized);
    CHECK(setenv("SURA_BACKEND", "blas", 1) == 0);
    config = RuntimeConfig::from_environment();
    CHECK(config.backend == Backend::blas);
    CHECK(config.execution_mode == ExecutionMode::serialized);
    CHECK(setenv("SURA_EXECUTION_MODE", "invalid", 1) == 0);
    try {
        RuntimeConfig::from_environment();
        CHECK(false);
    } catch (const std::invalid_argument &) {
    }
    NativeRuntime runtime;
    CHECK(!runtime.ready());
    CHECK(runtime.num_codebooks() == 0);
    std::string error;
    VoiceConditioning conditioning;
    CHECK(!runtime.extract_voice_conditioning({}, conditioning, error));
    CHECK(!error.empty());
    const std::atomic<bool> cancel{false};
    error.clear();
    CHECK(runtime.synthesize_stream("text", conditioning, "", cancel, {}, error) != 0);
    CHECK(!error.empty());
}

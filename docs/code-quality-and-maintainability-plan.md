# Maintenance record and verification

The [main README](../README.md) defines requirements and acceptance.
This record covers the 2026-12-21 maintenance pass. The [contributor guide](../CONTRIBUTING.md)
is the starting point for new changes. The [source map](../src/README.md)
connects symptoms and responsibilities to files.

## Review order

1. Preserve the pre-maintenance runtime settings and WebRTC work in a
   separate checkpoint. Establish a CPU Release baseline. The original
   test used assert for state transitions, which disappeared under NDEBUG.
2. Make test expressions unconditional. Exercise model-free loopback,
   bounds, cancellation, admission and maintenance exclusion.
3. Extract configuration, catalog, WAV decoding, cache and framing from
   the 2,442-line server translation unit. Check byte-exact PCM framing
   and cache validation separately.
4. Split startup, listener, HTTP, debug and WebSocket processing along
   existing execution boundaries. Retain one session object and strand.
   Keep the worker, reservations, join and output fence in their existing
   order. This improves navigation while several translation units now
   parse Boost headers independently.
5. Apply formatting in a separate commit. Document the two public C++
   headers. Add presets and check the same tests under instrumentation.
6. Extend the integration checks, run the private live server with the
   licensed voice, record results and automate the model-free checks.

## Reproducible checks

Run these commands from the root with the [developer tools](development/quality.md)
installed. Linux x86-64, GCC 13, CMake 3.28.3 and Ninja were used locally.

```sh
for preset in debug release asan ubsan coverage; do
    cmake --preset "$preset" &&
    cmake --build --preset "$preset" &&
    ctest --preset "$preset" || exit 1
done
cmake --build --preset debug --target format-check lint docs
python3 tools/check-doc-links.py
```

| Scope | Local result |
| --- | --- |
| Debug and Release, optional BLAS disabled | Six of six passed in each build |
| Default BLAS-enabled Release from a clean source export | Six of six passed. Vendored ggml-blas emitted two missing-field initializer warnings |
| AddressSanitizer and UndefinedBehaviorSanitizer | Six of six passed in each build |
| GCC coverage with gcovr 8.3 | Six of six passed, 1,045 of 2,464 project lines exercised (42.4%) |
| Profile preset | Four focused component tests passed |
| ThreadSanitizer with GCC 13.3 and libtsan2 14.2 | Unexpected memory mapping before execution, including an empty program |
| ThreadSanitizer with Clang 20.1.2 and matching compiler-rt | All six model-free tests passed on the same host |
| Clang-Format and Clang-Tidy 18.1.8 | Project checks passed |
| Doxygen 1.9.8 | Public API HTML generated with warnings treated as errors |
| Fresh clone | Local Markdown links, Ruff, ShellCheck and PyMarkdown passed without local persona data |
| Hadolint 2.12.0 | Placeholder Dockerfile passed lint only |

The [Clang procedure](development/quality.md#threadsanitizer-on-ubuntu-2404)
also passed ten consecutive admission tests. An independent deliberately
racy two-thread program triggered a data race report. The temporary Clang
build had no OpenMP. It exercised no live model inference.

Coverage excludes the vendored engine. It measures the model-free suite.
No race-safety or complete coverage claim follows from these checks.

## Live verification

Use the [tools guide](../tools/README.md) for server settings, the realtime
probe and the loopback smoke and acceptance commands. With the local model,
bundled neutral voice, CPU backend and overlap execution, both the smoke
check and the full default WebSocket acceptance driver passed. The driver
verified audio framing, input pressure, cancellation before and after audio,
the output fence, competing clients and disconnect recovery. A separate
65,536-byte output queue run with a 45-second stall budget reported output
pressure and admitted a subsequent turn. This test exercised the dialogue
limit before any audio was delivered. It does not replace a sustained
default-size slow-reader trial. The three-turn probe also returned valid
JSON including peak RSS. See [measurements](backend-benchmarks.md#maintenance-smoke-comparison-2026-12-21).

These are local process checks. Hosted Actions, Docker deployment, browser
playback and subjective listening are outside this verification. Keep
current reference URLs stable. Existing guides stay at documented paths,
with new development material grouped by topic.

## Live threading follow-up

Clang 20.1.2 with ThreadSanitizer enabled for the server, qwentts.cpp and
ggml completed the live checks on the same local model pair and bundled
neutral voice. The build used the CPU backend with no OpenMP or BLAS,
overlap execution, affinity 0–5, four talker threads, two codec threads and
stream width eight. See the [instrumented build commands](development/quality.md#live-inference-with-threadsanitizer).

The first run completed three full realtime turns before interruption.
A fresh loopback run checked cancellation after the first audio frame,
recovery after abrupt disconnect, cache refresh exclusion in both
directions, and admission after refresh. In 500 rounds with eight
simultaneous clients, every round admitted exactly one turn. SIGTERM
during audio exited successfully in 4.92 seconds. The finished run
reported no ThreadSanitizer warnings.

The ordinary CPU Release build also passed 500 rounds, held approximately
3.11 GiB resident across those rounds and shut down during audio in
0.51 seconds. These exercises cover one local model configuration and a
bounded sequence of connection and worker activity.

## Remaining work

- Add deterministic model-free
  coverage of successful turn delivery and write completion when a test
  seam can be introduced without changing hot-path ownership.
- Revisit clean build cost and incremental compile times before adding
  precompiled headers or additional shared abstractions.
- Keep Docker runtime validation open until the placeholder image is
  implemented. Choose a standalone source license before distribution.
  The bundled voice and engine have independent terms.

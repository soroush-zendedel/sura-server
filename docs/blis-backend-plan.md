# BLIS backend integration and benchmark plan

**Status: experimental host build and benchmarks completed; packaging and
thread-policy review remain open.** BLIS is currently selected in the
development CLI as a vendor-checked alias for the generic BLAS device. Product
requirements and acceptance criteria remain
authoritative in the [main README](../README.md).

## Goal

Build a separate CPU-only `qwen-tts` variant using BLIS through the pinned
`ggml-blas` backend, confirm that it selects and reports BLIS, validate
generated speech, then compare it with CPU, OpenBLAS, and oneMKL using the
existing benchmark inputs and measurements. Add the BLIS executable to the
backend matrix only after the standalone build and runtime checks pass.

Keep the CPU backend and current runtime defaults. Keep the BLIS experiment in
a separate build directory so its BLAS libraries cannot contaminate the other
backend builds. Do not claim a speed or quality benefit before measured runs
and listening checks.

## Source findings to verify during implementation

- The pinned `ggml-blas/CMakeLists.txt` already recognizes
  `GGML_BLAS_VENDOR=FLAME`, looks for the `blis` pkg-config module when it
  needs BLAS include metadata, and defines `GGML_BLAS_USE_BLIS`.
- The pinned `ggml-blas.cpp` includes `blis.h`, calls
  `bli_thread_set_num_threads(ctx->n_threads)`, and reports its BLAS device
  description as `BLIS`.
- CMake's `FindBLAS` vendor name for the reference BLIS implementation is
  `FLAME`. Confirm that the installed CMake version and BLIS package support
  that selection before relying on it. AMD AOCL can also expose BLIS APIs but
  is a distinct product/build and must be recorded separately from reference
  BLIS.
- The ggml runtime device remains named `BLAS`; `BLIS` is the vendor
  description. The CLI supports generic `--backend blas` and a vendor-checked
  `--backend blis` alias, which rejects non-BLIS builds and reports the
  detected vendor.
- Talker and codec inference can execute on separate workers. Verify whether
  `bli_thread_set_num_threads()` changes global BLIS state or is safe for
  concurrent calls in the installed build. Do not assume its behavior is
  thread-local. If it is process-global, establish a safe policy (for example,
  a fixed one-thread BLIS call policy or serialized setting/use) before
  overlapping talker and codec computation. Preserve ggml CPU fallback worker
  settings independently.

## Prerequisites and clean build

On Ubuntu 24.04, the tested package is `libblis-pthread-dev` version
`0.9.0-1`, with runtime package `libblis4-pthread`. It includes headers and
libraries but does **not** install `blis.pc`. The tested host used CMake
3.28.3 and GNU 13.3.0.

Check discovery before configuring:

```sh
dpkg-query -W libblis-pthread-dev libblis4-pthread
test -f /usr/include/x86_64-linux-gnu/blis-pthread/blis.h
ldconfig -p | grep libblis
cmake --version
```

Use a new build tree and select the `FLAME` vendor explicitly:

```sh
cmake -S . -B /tmp/sura-server-blis \
  -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=ON \
  -DGGML_BLAS_VENDOR=FLAME \
  -DBLAS_INCLUDE_DIRS=/usr/include/x86_64-linux-gnu/blis-pthread
cmake --build /tmp/sura-server-blis --target qwen-tts --parallel 6
```

If configuration cannot find BLIS, inspect the CMake `FindBLAS` result and
`blis.pc` search path. Set `PKG_CONFIG_PATH` or the supported CMake BLAS
include/library cache variables explicitly for the local installation; do
not fall back silently to another vendor. Check the configure output, link
command, and `ldd` output to confirm the binary resolves to the intended BLIS
libraries and does not also load OpenBLAS or oneMKL.

This command configured and built `qwen-tts` successfully. CMake selected
`/usr/lib/x86_64-linux-gnu/libblis.so`; `ldd` resolved `libblis.so.4` and no
OpenBLAS or oneMKL library. The build emitted two missing-field initializer
warnings in pinned ggml BLAS device properties.

## Runtime and output checks

1. Select the BLIS vendor explicitly:

   ```sh
   printf '%s\n' 'Hello there.' | /tmp/sura-server-blis/qwen-tts \
     --backend blis \
     --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
     --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
     --ref-wav personas/default/neutral.wav \
     --seed 41 -o /tmp/sura-blis-smoke.wav
   ```

2. Confirm startup logs report `backend=BLAS vendor=BLIS`; a rebuilt
   OpenBLAS binary rejects `--backend blis` before model loading.
3. Generate both buffered WAV output and callback-streamed WAV output. Check
   the WAV header, mono 24 kHz signed 16-bit PCM format, nonempty audio, and
   expected duration range.
4. Listen to the samples and inspect waveform/audio statistics. A successful
   process exit alone does not establish speech correctness.
5. Test the BLIS thread policy with talker and codec overlap enabled. Compare
   repeatable seeded output with the safe single-thread BLIS setting; check
   for clipping, noise-like output, truncation, duration drift, deadlocks, and
   regressions in callback order or cancellation behavior.
6. Record dynamic dependencies and runtime logs. Verify there is no accidental
   fallback to CPU or a different BLAS vendor for operations not supported by
   the BLAS backend; ggml CPU fallback is expected where applicable.

## Benchmark design

Use the same host, source revision, compiler flags, model pair, reference WAV,
text, sampling seed, stream width, worker counts, and benchmark driver across
CPU, OpenBLAS, oneMKL, and BLIS. Run one warm-up followed by at least three
measured repetitions for each configuration. Do not run competing benchmark
jobs at the same time. Record the actual physical CPU set and avoid treating
logical CPU count as available physical cores.

Include at least these configurations:

- CPU overlap and CPU serialized reference runs.
- OpenBLAS overlap, with its thread limit recorded.
- oneMKL overlap, with its validated thread policy recorded.
- BLIS overlap, with the BLIS library/version and its thread policy recorded.
- 3+3 talker/codec workers and 6+6 only as a clearly labeled
  oversubscription experiment on the six-physical-core reference host.

For every run capture first-audio latency including process startup, engine
synthesis time, generated audio duration, RTF, wall time, process CPU seconds
and average percent, peak RSS, codec queue high-water/wait metrics, return
code, and WAV/log paths. Keep user listening notes separate from objective
measurements. Compare audio output validity and duration before comparing
speed. Report per-run values plus median and arithmetic mean; do not report
only a best run.

The matrix driver requires `--backend cpu|openblas|onemkl|blis` and runs only
that backend, with an independent `--mode overlap|serialized` choice. The
fresh comparison completed three measured repetitions per backend/mode/worker
row without a separate warm-up. Do not rerun already completed backends unless
the inputs, build, or measurement method intentionally changes. Partial output
from an interrupted warm-up attempt is excluded from the report.

## Implementation checklist

### Host and build discovery

- [x] Choose the exact implementation to evaluate: reference FLAME BLIS or
  AMD AOCL's BLIS-compatible path; do not merge results from different
  implementations under one label.
- [x] Install the development package and record version, configuration,
  thread runtime, compiler, and CMake version.
- [x] Confirm package headers and BLIS libraries resolve to the intended
  Ubuntu pthread installation (`blis.pc` is not shipped).
- [x] Configure a clean Release tree with `GGML_BLAS_VENDOR=FLAME` and
  `SURA_ENABLE_BLAS=ON`; record CMake's selected library and headers.
- [x] Build `qwen-tts`; inspect the final link and dynamic dependencies for
  BLIS and absence of unintended BLAS implementations.
- [x] Confirm the CPU-only configuration remains available and builds without
  BLIS when `SURA_ENABLE_BLAS=OFF`.

### Runtime identity and correctness

- [x] Confirm the BLAS device reports `vendor=BLIS` at startup for the BLIS
  binary and that other vendor builds do not report BLIS.
- [x] Add `--backend blis` as a vendor-checked alias and verify rejection on a
  rebuilt OpenBLAS binary. Generic `--backend blas` remains available.
- [x] Complete short buffered and streamed smoke runs; both emitted 0.64 s,
  mono 24 kHz, 16-bit WAV samples and reported BLIS. Long-sample listening
  review remains open.
- [ ] Confirm the installed BLIS implementation's thread-control scope and
  safety for concurrent talker/codec graphs. Existing overlap timings are
  measurements, not acceptance of an undocumented thread-control policy.
- [ ] Repeat callback ordering, cancellation/output fencing, and clean-shutdown
  checks specifically with BLIS after its thread policy is established.
- [ ] Record focused commands and results below, clearly distinguishing
  reproducible checks from user-reported listening checks.

### Benchmark integration and report

- [x] Extend `tools/run-cpp-backend-matrix.py` with a BLIS executable argument
  and backend-only selection.
- [x] Update `tools/README.md` with BLIS build requirements and a ready-to-run
  benchmark command after the implementation has been verified.
- [x] Run three measured samples per reported selected worker configuration.
  The report has no separate warm-up; do not rerun completed cases unless the
  method intentionally changes.
- [x] Capture per-run latency, CPU, RTF, median, mean, and WAV links.
- [x] Add BLIS results and interpretation to `docs/backend-benchmarks.md`,
  including host, thread policy, limitations, and listening feedback status.
- [x] Update README and `docs/interface-reference.md` for the CLI selector
  and BLIS build behavior. Keep this plan as a
  procedural guide; the README remains authoritative for product support.

## Verification log

Verified on Ubuntu 24.04.3 with BLIS pthread 0.9.0-1, CMake 3.28.3, and GNU
13.3.0. The clean build and dynamic dependencies are recorded above. Buffered
and streamed short smokes succeeded. Three BLIS serialized repetitions at both
3+3 and 6+6 also completed; their results and WAV links are in
`backend-benchmarks.md`. The different talker/codec thread-count policy,
long-sample listening review, and separate warm-up protocol remain open.

## References

- [BLIS project documentation](https://github.com/flame/blis)
- [CMake `FindBLAS` documentation](https://cmake.org/cmake/help/latest/module/FindBLAS.html)
- [ggml BLIS build guide](https://github.com/ggml-org/llama.cpp/blob/master/docs/backend/BLIS.md)
- [Pinned ggml BLAS CMake integration](../third_party/qwentts.cpp/ggml/src/ggml-blas/CMakeLists.txt)
- [Pinned ggml BLAS execution and thread-control code](../third_party/qwentts.cpp/ggml/src/ggml-blas/ggml-blas.cpp)

## Glossary

- **Backend:** The engine interface that runs graph operations on a device.
  Here the runtime device is `BLAS`, with BLIS as its linked vendor.
- **BLAS:** Basic Linear Algebra Subprograms, a common interface for matrix
  operations used by inference engines.
- **BLIS:** BLAS-like Library Instantiation Software, the CPU math library
  installed for this experiment.
- **CBLAS:** The C language interface for calling BLAS operations.
- **FLAME:** The CMake `FindBLAS` vendor name used to select reference BLIS.
- **Overlap:** Running talker inference and codec decoding concurrently.
- **pkg-config:** A tool and metadata format used to locate native library
  headers and linker flags. Ubuntu's BLIS package tested here omits `blis.pc`.
- **pthread:** POSIX threads, the threading implementation selected by the
  Ubuntu BLIS package.
- **Vendor-checked alias:** A CLI name such as `blis` that checks which
  library the executable links before selecting the generic `BLAS` device.

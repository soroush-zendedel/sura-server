# Intel oneMKL backend plan

**Status: oneMKL installed and implemented; short and long model-backed
streaming checks pass after limiting MKL SGEMM to one thread per call.** The
initial multithreaded run produced distorted, overlong output and was stopped;
that defect and its correction are recorded below. Project requirements and
acceptance criteria remain authoritative in the [main README](../README.md).

## Goal

Build and compare a CPU-only `qwen-tts` variant using Intel oneMKL, then make
its output available for the same quality and performance listening checks as
the CPU and OpenBLAS variants. Keep the existing mode policy: buffered output
defaults to the build's BLAS vendor, while callback streaming defaults to CPU
overlap. Either backend remains explicitly selectable for callback streaming.

## Source findings

- The vendored ggml code already has an Intel BLAS vendor path. With
  `GGML_BLAS_VENDOR=Intel10_64lp`, it finds the `mkl-sdl` pkg-config module,
  compiles `ggml-blas` with `GGML_BLAS_USE_MKL`, and calls
  `mkl_set_num_threads()` for the backend worker count.
- oneMKL is a **build-time BLAS vendor**, not a separate ggml device/backend.
  A binary linked to oneMKL still selects the runtime device as `BLAS` and
  uses the generic `BLAS` device. It cannot switch between OpenBLAS and oneMKL
  at runtime. The development CLI's `--backend mkl` is a vendor-checked alias
  that validates the linked MKL vendor before selecting that device.
- The CLI accepts `--backend cpu|blas|mkl|blis`. `mkl` checks the compiled `BLAS`
  device description and maps to the generic `BLAS` selector only when that
  description is `MKL`.
- The vendored ggml BLAS backend uses `mkl_set_num_threads_local(1)` for both
  `MUL_MAT` and `OUT_PROD`. Initial model-backed checks showed heavily distorted
  output with six MKL threads. A thread-local one-thread policy produced
  speech-like output and avoids racing process-wide MKL thread settings across
  overlapping talker and codec workers. CPU fallback thread settings remain
  configurable.
- The user installed and activated Intel oneMKL 2026.3. `mkl-sdl` is
  discoverable. A clean Release build configured with GNU 13.3.0 and
  `Intel10_64lp`; CMake found MKL LP64/threaded libraries and built
  `qwen-tts`. Initial multi-threaded audio was distorted and continued well
  past the CPU/OpenBLAS output lengths. Limiting MKL SGEMM to one thread per
  call corrected the short waveform and a long same-seed run completed at
  29.12 seconds.
- This initial scope is CPU-only. Do not enable SYCL or any oneMKL GPU path.

The vendored BLAS build logic is in
[`ggml/src/ggml-blas/CMakeLists.txt`](../third_party/qwentts.cpp/ggml/src/ggml-blas/CMakeLists.txt).
It uses CMake `FindBLAS`, then pkg-config `mkl-sdl` for Intel include metadata
when needed. Its MKL backend description is `MKL`, while the ggml device name
is `BLAS`.

## Installation and activation

For Ubuntu/Debian, Intel currently documents two relevant packages:

- `intel-oneapi-mkl-devel` for compiling and linking applications.
- `intel-oneapi-mkl` for runtime-only use.

Use the development package for this project. If the Intel oneAPI APT source is
not configured, follow the repository setup on Intel's
[oneMKL download and installation page](https://www.intel.com/content/www/us/en/developer/tools/oneapi/onemkl-download.html),
then install the package:

```sh
sudo apt update
sudo apt install intel-oneapi-mkl-devel
```

Start a fresh shell and load Intel's environment before configuring/building.
The environment script sets `MKLROOT`, library paths, CMake search paths, and
`PKG_CONFIG_PATH`:

```sh
. /opt/intel/oneapi/setvars.sh
pkg-config --modversion mkl-sdl
pkg-config --cflags --libs mkl-sdl
```

If the installation uses a different oneAPI prefix, source its `setvars.sh`
from that prefix. Intel documents these environment variables in its
[oneMKL Linux developer guide](https://www.intel.com/content/www/us/en/docs/onemkl/developer-guide-linux/2026-2/setting-environment-variables.html).
Do not install into the project's Python virtual environment; oneMKL is a
native system/build dependency.

## Build and select

Use a new build directory so cached OpenBLAS paths cannot leak into this
configuration. From the `sura-server` root:

```sh
. /opt/intel/oneapi/setvars.sh
cmake -S . -B /tmp/sura-server-onemkl \
  -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=ON \
  -DGGML_BLAS_VENDOR=Intel10_64lp
cmake --build /tmp/sura-server-onemkl --target qwen-tts --parallel 6
```

The `Intel10_64lp` choice requests the 64-bit LP64 threaded BLAS interface.
Current ggml source uses `mkl-sdl` pkg-config metadata for the Intel vendor.
The upstream ggml build guidance also uses this vendor name; it recommends
Intel's `icx`/`icpx` compilers when building specifically to expose additional
Intel CPU instruction sets, but this project should first test the existing
GCC toolchain with oneMKL to isolate the library-vendor effect.

The runtime selectors are:

```sh
qwen-tts --backend mkl ...
qwen-tts --backend blas ...
```

Buffered WAV mode uses oneMKL through the compiled BLAS device by default when
available. For streaming overlap, `--backend mkl` selects oneMKL explicitly;
normal streaming defaults to CPU overlap. The CLI reports both the generic
backend and its vendor, for example `backend=BLAS vendor=MKL`.

## Implementation phases

1. **Host readiness — complete:** install the oneMKL development package,
   source `setvars.sh`, and confirm `mkl-sdl` version 2026.3.
2. **Build integration — complete:** clean Release configure found MKL LP64
   and threaded libraries and built the CLI. Keep BLAS optional and retain CPU
   fallback for unsupported ggml operations.
3. **Vendor selection — complete:** the CLI has a checked `--backend mkl`
   alias and emits the compiled BLAS vendor. A non-MKL binary rejects the
   selector before model loading.
4. **Runtime smoke — complete for the tested CLI paths:** `ldd` resolves MKL
   LP64, threaded, core, and Intel OpenMP libraries when `setvars.sh` is active.
   Short buffered and long streaming generations completed with
   `backend=BLAS vendor=MKL` and speech-like waveform statistics after the
   thread-local one-thread correction.
5. **Controlled comparison:** use the same source revision, model pair,
   reference WAV, text, seed, width, thread limits, and host settings for CPU,
   OpenBLAS, and oneMKL. Run at least three short samples and one longer
   listening sample per backend. Record TTFA, generated duration, RTF, wall
   time, CPU time/utilization, peak RSS, queue wait, and output framing.
6. **Listening and adoption:** give the user clearly labeled WAVs for direct
   listening. Preserve user-reported naturalness/voice similarity separately
   from measured latency. Keep the mode defaults CPU for streaming and the
   selected BLAS vendor for buffered output unless the results justify a
   documented policy change.
7. **Documentation acceptance:** update the main README and
   `docs/interface-reference.md` with verified install/build/runtime commands,
   vendor identity, flags, measured results, and remaining platform limits.

## Acceptance checklist

- [x] oneMKL development files are installed and `mkl-sdl` 2026.3 is discoverable.
- [x] Clean Release configure selects `Intel10_64lp` and links oneMKL.
- [x] CLI accepts the vendor-checked `--backend mkl` selector and reports the
  BLAS vendor in startup logs.
- [x] Runtime logs and dynamic dependencies prove the selected BLAS vendor is
  MKL, not OpenBLAS; the selector rejects the OpenBLAS build.
- [x] A short seeded callback-streaming MKL smoke produced a WAV.
- [x] Long-text output completes at a comparable duration after limiting MKL
  SGEMM to one thread per call.
- [x] Buffered output and streaming output both produce speech-like waveform
  levels with the corrected build.
- [x] `--backend mkl` works for buffered and callback-streaming smoke paths;
  broader cancellation/order acceptance remains covered by the generic engine
  checks, not a separate oneMKL fault-injection suite.
- [x] CPU, OpenBLAS, and oneMKL controlled comparisons are reported in
  `backend-benchmarks.md`, including the targeted oneMKL serialized runs.
- [x] README and interface reference describe only verified support.
- [ ] Recheck oneMKL callback ordering/cancellation under the exact build and
  runtime after any engine or backend-thread-policy change.

## References

- [Intel oneMKL download/install page](https://www.intel.com/content/www/us/en/developer/tools/oneapi/onemkl-download.html)
- [Intel oneMKL Linux environment setup](https://www.intel.com/content/www/us/en/docs/onemkl/developer-guide-linux/2026-2/setting-environment-variables.html)
- [CMake `FindBLAS` Intel vendor requirements](https://cmake.org/cmake/help/latest/module/FindBLAS.html)
- [ggml/llama.cpp BLAS build notes](https://github.com/ggml-org/llama.cpp/blob/master/docs/build.md)

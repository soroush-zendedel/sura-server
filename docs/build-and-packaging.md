# Building and packaging `sura-server`

This guide explains how the standalone C++ project is intended to compile and
package its third-party inference engine. It is written for developers new to
C++ builds and Docker packaging.

**Current state:** the root CMake project builds the native runtime core,
vendored inference engine, and local WebSocket executable. A release tool
packages the Linux x86_64 executable, launcher, installer, runtime libraries,
licenses and default persona. The `Dockerfile` and Compose file remain
placeholders. See the [release guide](first-release.md) for supported Linux
runtime requirements and tagged publication behavior.

Product behavior and acceptance requirements live in the project
[`README.md`](../README.md). This guide explains the build mechanics.

## The pieces and how they fit

```text
source code
   ├── sura-server C++ WebSocket executable
   ├── vendored qwentts.cpp Qwen inference core
   └── vendored ggml core + CPU backend
          │
          ▼ CMake configures, compiles, and links
     native executable
          │
          ▼ Docker packages executable and runtime files
   sura-server CPU container
          │ reads at runtime
   /app/models + /app/personas volumes
```

- **CMake** reads build descriptions (`CMakeLists.txt`), configures a native
  build, and creates the platform build files.
- **A C++ compiler** builds `.cpp` and `.c` sources into object files.
- **A linker** combines object files and libraries into the `sura-server`
  executable. `qwentts.cpp` and `ggml` are third-party source dependencies,
  not Python packages.
- **Docker** first builds native code in a builder stage, then copies the
  executable and runtime requirements into a smaller runtime image.
- **GGUF weights and persona WAVs** are runtime data, not compiled into the
  executable. They live in image defaults or persistent named volumes.

## Source layout

```text
sura-server/
  CMakeLists.txt                 # top-level native runtime build
  src/runtime.cpp                # native qwentts runtime adapter
  src/main.cpp                   # listener, shutdown and restart
  src/server/                    # HTTP, WebSocket, worker and service state
  src/config/                    # environment, CLI and settings
  src/persona/                   # catalogs, conditioning cache and refresh
  src/audio/                     # reference WAV decoding
  src/protocol/                  # binary framing
  src/protocol_core.cpp          # bounded transport-independent turn state
  include/sura-server/           # runtime and protocol-core headers
  tests/                         # model-free unit and loopback tests
  third_party/qwentts.cpp/       # pinned Qwen inference source
    CMakeLists.txt
    src/                         # qwentts.cpp inference implementation
    ggml/                        # pinned ggml core and CPU backend
      CMakeLists.txt
      src/ggml-cpu/              # CPU kernels
      include/                   # public ggml headers
  Dockerfile                     # currently a placeholder
  compose.yaml                   # currently a placeholder
```

The engine snapshot revisions are recorded in the root project README and
vendored component READMEs. Keep each license with its corresponding source.
Updating either third-party snapshot requires recording the new revision and
rechecking compatibility.

## Intended compile order

### 1. Configure the `ggml` CPU library

`qwentts.cpp/CMakeLists.txt` includes `ggml` with `add_subdirectory(ggml)`, so
the CPU dependency is compiled as part of the engine build. No separate Python
environment, package installation, or llama.cpp installation is involved.
The vendored engine CMake configuration forces non-CPU backends off and the
CPU backend on.

The engine depends on custom ggml operations required by the Qwen codec
pipeline. Keep the matching pinned `ggml` revision; do not substitute a random
system ggml installation. The project enables its CPU BLAS backend by default,
so install a supported BLAS development library (for example OpenBLAS) before
configuring. Use `-DSURA_ENABLE_BLAS=OFF` to omit BLAS deliberately.

### 2. Compile the Qwen inference core

The upstream engine CMake defines `qwen-core`, which contains Qwen inference
and links against ggml. It also defines a `qwen-tts` CLI used as a native smoke
tool and `test-abi-c` to check the public C ABI. The optional shared `qwen`
library is not needed if `sura-server` links directly to `qwen-core` in the
same CMake build.

The preferred packaging design is to link `sura-server` to the engine target
inside one CMake build. This avoids shipping a Python binding and keeps model
inference in the native server process.

### 3. Compile the `sura-server` executable

The top-level CMake project should add the vendored engine, create a
`sura-server` executable from `src/`, and link it to `qwen-core`, CPU ggml
libraries, threads, and the selected C++ WebSocket dependency. The server
should call the engine API to initialize the model pair, prepare persona
conditioning, synthesize frames, and close the model context.

The vendored `qwentts.cpp/CMakeLists.txt` now uses its own source and binary
directory variables for target include paths, so it can be included through
`add_subdirectory()`. The root `sura-runtime` target links to `qwen-core`.
Configure from a clean build directory to verify target include and link paths;
do not add machine-specific absolute paths.

The default ggml build may create shared libraries depending on platform and
CMake options. Prefer static ggml libraries for a simpler runtime image when
the pinned CPU build supports that choice. The final executable can still
depend on the platform C runtime; “static ggml” does not necessarily mean a
fully static executable.

## Intended local build commands

Install the WebSocket service's native build dependencies on Ubuntu/Debian:

```bash
sudo apt update
sudo apt install build-essential cmake libboost-system-dev libboost-json-dev libopenblas-dev
```

Build the native service with:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target sura-server sura-runtime qwen-tts test-abi-c --parallel
```

The first command configures; the second compiles. `build/` is generated output
and must remain ignored. The executable loads models at startup and listens on
loopback by default. See the [interface reference](interface-reference.md) and
[WebSocket protocol](websocket-protocol.md) before connecting a client.

The build should fail clearly if compiler/CMake prerequisites, pinned ggml
sources, or supported CPU features are missing. It should not download model
weights as a build side effect.

### Choose GCC or Clang

The native Release presets each configure a separate build directory.
With Ninja and the build dependencies installed, install GCC and G++ for
the GCC presets or Clang and Clang++ for the Clang preset. The
`release-openblas` preset uses GCC and enables OpenBLAS.

```bash
cmake --preset release-gcc
cmake --build --preset release-gcc --target sura-server

cmake --preset release-clang
cmake --build --preset release-clang --target sura-server

cmake --preset release-openblas
cmake --build --preset release-openblas --target sura-server
```

The executables are `build/release-gcc/sura-server`,
`build/release-clang/sura-server`, and `build/release-openblas/sura-server`.
They accept the same server options. The GCC and Clang presets disable
optional BLAS; `release-openblas` enables the OpenBLAS vendor. The OpenBLAS
build retains the CPU backend and supports runtime selection with
`--backend cpu|blas` or `SURA_BACKEND=cpu|blas`.

For a custom build, use `-DSURA_COMPILER=gcc` or
`-DSURA_COMPILER=clang` in a fresh CMake build directory. The choice
applies to the C and C++ sources of both the service and its vendored
engine. For a versioned installation, give CMake the matching pair
explicitly, as in this CPU build with Clang 20.

```bash
cmake -S . -B build-clang20 -DCMAKE_BUILD_TYPE=Release \
  -DSURA_COMPILER=clang -DCMAKE_C_COMPILER=clang-20 \
  -DCMAKE_CXX_COMPILER=clang++-20 -DSURA_ENABLE_BLAS=OFF
cmake --build build-clang20 --target sura-server --parallel
```

For a comparison using the benchmark's threading settings, add
`-DGGML_OPENMP=OFF` for both compilers. Compiler selection happens at
build time. Start the resulting executable normally.

Local verification on Ubuntu 24.04 built the GCC CPU and OpenBLAS presets and
passed all six model-free tests with GCC 13.3; GCC and Clang CPU builds also
passed their checks. Run `ctest --preset release-gcc`,
`ctest --preset release-clang`, or `ctest --preset release-openblas` after
building the matching preset. The configure step also rejected an unknown
compiler selector and a Clang request in a build directory configured for GCC.

## Docker multi-stage build

The Dockerfile should have two stages:

1. **Builder stage:** install CMake, a C/C++ toolchain, and required build
   utilities; configure the CPU-only CMake project; compile `sura-server` and
   required native libraries.
2. **Runtime stage:** start from a compatible small Linux base; copy the
   executable and any required shared libraries; create `/app/models`,
   `/app/personas`, and cache directories; set a non-root user; define the
   server entrypoint and health check.

Do not install compilers or Python in the runtime image unless an implemented
runtime feature requires them. Do not copy all of `third_party/` into the
runtime stage. Do not bake large model weights or personal recordings into
the image by default.

The target deployment flow will be:

```bash
docker compose build sura-server
docker compose up -d sura-server
docker compose ps
docker compose logs -f sura-server
```

These commands become valid once `Dockerfile` and `compose.yaml` contain the
implemented service, health check, private network, and named volumes.

## Runtime model and persona files

The compiled executable does not contain model weights. At runtime,
`sura-server` loads its talker and codec from `/app/models` and personas from
`/app/personas`. Compose should mount named volumes at those paths and use
Docker's first-use initialization behavior to populate new named volumes from
approved image defaults where applicable.

The explicit pinned model setup command and its supported files are documented
in [asset-operations.md](asset-operations.md). Downloads should persist in the
models volume. Ordinary startup should either load an available compatible
model or report not-ready with an actionable diagnostic. It should not silently
download hundreds of megabytes.

## Updating or inspecting third-party code

- Keep `qwentts.cpp` and `ggml` revisions paired and recorded.
- Keep their upstream licenses and attribution files.
- Retain only source needed for the CPU inference build, its ABI, and focused
  verification. Confirm CMake/include references before removing files.
- Do not copy `libggml` or `libqwen` from a machine's system paths.
- Record local compatibility patches so a future upstream update can reapply
  or eliminate them deliberately.

## Remaining deployment milestones

1. Add the Docker builder/runtime stages and Compose configuration, keeping the
   inference endpoint private and using persistent named volumes.
2. Provide an explicit, pinned model setup operation and persona catalog/cache.
3. Add model-backed service checks for audio framing, cancellation, disconnect,
   restart, and resource limits using the supported container configuration.
4. Integrate and verify the Sura client against the documented protocol.

The [first-release guide](first-release.md) describes the verified native
source archive workflow. Docker packaging remains planned.

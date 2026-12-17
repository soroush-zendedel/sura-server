# Building and packaging `sura-server`

This guide explains how the standalone C++ project is intended to compile and
package its third-party inference engine. It is written for developers new to
C++ builds and Docker packaging.

**Current state:** this is a plan, not a runnable build recipe yet. The root
`CMakeLists.txt` is a skeleton, `src/` has no server implementation, and the
`Dockerfile` is a placeholder. Do not expect `cmake --build`, Docker build, or
Compose startup to work until the implementation steps below are completed.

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
  CMakeLists.txt                 # top-level build; currently a placeholder
  src/                           # server executable and protocol code
  include/                       # server-owned headers
  tests/                         # protocol and native integration tests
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
system ggml installation.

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

**Integration issue to solve:** the vendored `qwentts.cpp/CMakeLists.txt`
currently uses `CMAKE_SOURCE_DIR` for engine source paths. When included by
`add_subdirectory()` from `sura-server`, `CMAKE_SOURCE_DIR` points to the
`sura-server` root, not the vendored engine. Before using it as a subdirectory,
make a small documented compatibility patch that uses the engine's own source
and binary directory variables (or otherwise guarantees correct include paths).
Then configure from a clean build directory and verify target include/link
paths. Do not add machine-specific absolute paths.

The default ggml build may create shared libraries depending on platform and
CMake options. Prefer static ggml libraries for a simpler runtime image when
the pinned CPU build supports that choice. The final executable can still
depend on the platform C runtime; “static ggml” does not necessarily mean a
fully static executable.

## Intended local build commands

Once the top-level targets and CMake integration are implemented, the normal
developer cycle should look like:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --target sura-server qwen-tts test-abi-c --parallel
```

The first command configures; the second compiles. `build/` is generated output
and must remain ignored. These are **future intended commands** and will not
work with the current placeholder top-level CMake file.

The build should fail clearly if compiler/CMake prerequisites, pinned ggml
sources, or supported CPU features are missing. It should not download model
weights as a build side effect.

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

Model downloads should be an explicit setup command and should persist in the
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

## Milestones before this guide can become executable

1. Confirm the full `ggml` source is complete and matches the recorded revision.
2. Fix and document engine CMake subdirectory path assumptions.
3. Add a minimal native smoke target that links `qwen-core`, loads the target
   model pair, and emits valid audio on CPU.
4. Implement the WebSocket server and turn lifecycle, then link it to the same
   engine target.
5. Add the actual Docker builder/runtime stages and Compose configuration.
6. Run CPU compilation, ABI smoke, model smoke, and container-level checks;
   record exact commands and observed output here.

# Runtime interface reference

This guide records settings implemented by the current native runtime core.
Project requirements and acceptance criteria remain authoritative in the
[main README](../README.md). The WebSocket service and executable entry point
are still in progress, so this setting is not yet wired to Docker Compose.

## Runtime environment

| Variable | Values | Default | Effect |
| --- | --- | --- | --- |
| `SURA_BACKEND` | `cpu`, `blas` | `cpu` | Selects the qwentts backend during native model initialization. |

Values are lowercase and exact. An unset or empty variable selects `cpu`; any
other value is rejected with a configuration error. The runtime maps this
setting to qwentts' low-level `GGML_BACKEND` only during `qt_init()` and then
restores the previous process environment. CPU remains the fallback device for
operations the BLAS backend does not implement.

At this stage, `SURA_BACKEND` must be present in the process environment.
Automatic `.env` file loading and Compose forwarding have not been implemented.

`blas` is available only in builds configured with `-DSURA_ENABLE_BLAS=ON`
and a supported BLAS development library. `SURA_ENABLE_BLAS` defaults to `ON`
in the root and vendored CMake projects. Set it to `OFF` to build without BLAS.
If BLAS was not built or cannot be loaded, native initialization fails with
the engine's diagnostic. There is no silent fallback to CPU for an explicit
`blas` choice. The setting selects a CPU backend; it does not enable GPU
support.

The engine chooses its CPU thread count automatically by default. The native
initialization adapter accepts an explicit positive thread count for a future
server configuration, but no server-owned environment variable for that
setting has been implemented yet.

## Current integration boundary

`RuntimeConfig::from_environment()` reads `SURA_BACKEND`, and
`NativeRuntime::initialize()` applies it while initializing the pinned native
engine. There is not yet a `sura-server` process entry point to call these
functions, nor Docker/Compose environment wiring. Thus these are implemented
runtime-core interfaces, not a ready-to-run server configuration. The
standalone vendored `qwen-tts` CLI continues to select a backend through
`GGML_BACKEND` directly.

## Focused build verification

Configure and compile the CPU runtime core with:

```sh
cmake -S . -B /tmp/sura-server-cpu -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=OFF
cmake --build /tmp/sura-server-cpu --target sura-runtime --parallel
```

The normal build enables BLAS by default. Install an OpenBLAS development
package and configure a separate build directory to select its vendor:

```sh
cmake -S . -B /tmp/sura-server-blas -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=ON -DGGML_BLAS_VENDOR=OpenBLAS
cmake --build /tmp/sura-server-blas --target sura-runtime --parallel
```

Verified on this host on 2026-12-17: both commands configured and built
`sura-runtime` successfully with GNU C/C++ 13.3.0. The BLAS build found
OpenBLAS 0.3.26 and built `ggml-blas`; it emitted two missing-field initializer
warnings in the pinned BLAS backend source. These builds verify compilation
only. They do not load model weights or exercise a WebSocket server.

A fresh root build with no BLAS option also configured and built
`sura-runtime`; CMake found the system BLAS libraries and included
`ggml-blas`. This confirms `SURA_ENABLE_BLAS` is on by default.

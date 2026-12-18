# Runtime interface reference

This guide records settings implemented by the native runtime and local
WebSocket executable.
Project requirements and acceptance criteria remain authoritative in the
[main README](../README.md). Docker Compose wiring is not implemented.

## Runtime environment

The native engine ABI also accepts the internal `cpu_stream_frames` init
field, exposed to the development `qwen-tts` CLI as `--stream-frames 1|2|4|8`.
It caps the streaming codec ramp while retaining the initial 1, 2, 4 sequence
up to that cap. The CLI option only affects streaming callback mode; ordinary
buffered WAV synthesis is unaffected. This is an engine/benchmark control,
not yet a server environment variable or Docker setting. Zero at the C ABI
selects the legacy cap of eight frames.

| Variable | Values | Default | Effect |
| --- | --- | --- | --- |
| `SURA_BACKEND` | `cpu`, `blas` | `cpu` | Selects the qwentts backend during native model initialization. |

Values are lowercase and exact. An unset or empty variable selects `cpu`; any
other value is rejected with a configuration error. The runtime maps this
setting to qwentts' low-level `GGML_BACKEND` only during `qt_init()` and then
restores the previous process environment. CPU remains the fallback device for
operations the BLAS backend does not implement.

Unset or empty `SURA_BACKEND` selects `cpu`. Automatic `.env` file loading
and Compose forwarding have not been implemented.

## Local WebSocket executable

Build dependencies and exact CMake targets are listed in
[build-and-packaging.md](build-and-packaging.md). The executable's current
command line is:

| Option | Required | Default | Effect |
| --- | --- | --- | --- |
| `--talker FILE` | Yes | — | Talker GGUF path. |
| `--codec FILE` | Yes | — | 12 Hz codec GGUF path. |
| `--persona-wav FILE` | Yes | — | Mono 24 kHz signed PCM16 WAV, at most 20 MiB. |
| `--persona-id ID` | No | `default` | The single persona ID accepted in `start` messages. |
| `--host ADDRESS` | No | `127.0.0.1` | Listener bind address. Binding `0.0.0.0` must be limited to a trusted private network. |
| `--port PORT` | No | `1129` | TCP port in `1..65535`. |
| `--backend cpu\|blas` | No | `SURA_BACKEND` or `cpu` | Backend for the native runtime. |
| `--threads N` | No | Automatic | Explicit talker worker count; `0` keeps automatic selection. |
| `--codec-threads N` | No | Automatic | Explicit codec worker count; `0` keeps automatic selection. |
| `--stream-frames N` | No | Engine default (`8`) | Streaming chunk cap: `1`, `2`, `4`, or `8`. |
| `--max-audio-queue-bytes N` | No | `1048576` | Maximum queued binary audio bytes per connection, including SURA frame headers; allowed range `65536..67108864`. |
| `--websocket-idle-timeout-seconds N` | No | `300` | WebSocket idle timeout; `0` disables it, maximum `86400`. |
| `--help` | No | — | Print command-line help. |

Start the local service with configured paths:

```sh
./build/sura-server --talker "$TALKER" --codec "$CODEC" \
  --persona-wav "$PERSONA_WAV" --persona-id default \
  --host 127.0.0.1 --port 1129
```

If the files cannot be loaded, the process still opens the listener in
`not_ready` state. It does not download assets. The WebSocket path, required
subprotocol, events, input limits, and binary audio layout are in
[websocket-protocol.md](websocket-protocol.md).

`blas` is available only in builds configured with `-DSURA_ENABLE_BLAS=ON`
and a supported BLAS development library. `SURA_ENABLE_BLAS` defaults to `ON`
in the root and vendored CMake projects. Set it to `OFF` to build without BLAS.
If BLAS was not built or cannot be loaded, native initialization fails with
the engine's diagnostic. There is no silent fallback to CPU for an explicit
`blas` choice. The setting selects a CPU backend; it does not enable GPU
support.

## Standalone `qwen-tts` backend selection

The development CLI has a separate mode-aware default. Codec/talker overlap
applies to callback streaming (`-o -`); buffered batch output decodes after
generation without stage overlap.

| CLI option | Values | Default | Effect |
| --- | --- | --- | --- |
| `--backend` | `cpu`, `blas`, `mkl`, `blis` | Automatic by output mode | Explicitly selects CPU or the build's BLAS device; `mkl` and `blis` validate the linked BLAS vendor. |

With no `--backend` and no non-empty `GGML_BACKEND` override, buffered WAV
output selects BLAS when available and otherwise CPU. Callback streaming with
`-o -` selects CPU. A non-empty `GGML_BACKEND` preserves the legacy explicit
override; `--backend` takes precedence over it. Explicit BLAS selection fails
if the build lacks a working BLAS backend. The selected backend appears in the
CLI log. This policy applies to the standalone development CLI only; the
server runtime's `SURA_BACKEND` selects one backend per initialized runtime,
and the local WebSocket process also accepts `--backend cpu|blas` to override
that environment value. Either selected backend can run the overlap executor
when streaming callbacks are active.

Intel oneMKL is a CMake-selected vendor for the generic ggml `BLAS` backend.
`--backend mkl` verifies that the linked BLAS device reports MKL, then selects
that `BLAS` device. It fails on CPU-only or non-MKL BLAS builds. The oneMKL
SGEMM path is limited to one thread per call using MKL's thread-local control;
the configured worker count still applies to CPU fallback operations. This
avoids the distorted model audio observed with multithreaded MKL calls. A
short smoke and a same-seed long streaming sample completed successfully on
this host.
See the [oneMKL plan](onemkl-backend-plan.md) for build and verification steps.

BLIS is another build-time vendor for the generic ggml `BLAS` device.
`--backend blis` verifies that the device description is `BLIS` and rejects
other BLAS vendors. On Ubuntu 24.04 with `libblis-pthread-dev`, configure a
separate build with `-DGGML_BLAS_VENDOR=FLAME` and
`-DBLAS_INCLUDE_DIRS=/usr/include/x86_64-linux-gnu/blis-pthread`; this package
does not provide `blis.pc`. The verified build reports `backend=BLAS
vendor=BLIS`, and short buffered and streamed samples completed. See the
[BLIS plan and verification log](blis-backend-plan.md) for commands, scope,
and the thread-policy caveat. The measured long-text comparison and WAV links
are in the [backend benchmark report](backend-benchmarks.md).

Examples:

```sh
# Buffered output: BLAS by default when built.
printf '%s\n' 'Hello there.' | qwen-tts --model talker.gguf --codec codec.gguf \
  --ref-wav neutral.wav -o batch.wav

# Streamed output: CPU overlap by default.
printf '%s\n' 'Hello there.' | qwen-tts --model talker.gguf --codec codec.gguf \
  --ref-wav neutral.wav -o - > stream.wav

# Force either backend in either mode.
printf '%s\n' 'Hello there.' | qwen-tts --backend blas --model talker.gguf \
  --codec codec.gguf --ref-wav neutral.wav -o - > stream-blas.wav

# Intel oneMKL build: vendor-checked MKL SGEMM with its verified one-thread policy.
printf '%s\n' 'Hello there.' | qwen-tts --backend mkl --model talker.gguf \
  --codec codec.gguf --ref-wav neutral.wav -o - > stream-mkl.wav

# BLIS build: vendor-checked BLIS selection.
printf '%s\n' 'Hello there.' | qwen-tts --backend blis --model talker.gguf \
  --codec codec.gguf --ref-wav neutral.wav -o - > stream-blis.wav
```

The engine chooses its CPU thread count automatically by default. The native
initialization adapter accepts an explicit positive thread count for a future
server configuration, but no server-owned environment variable for that
setting has been implemented yet.

## Current integration boundary

`RuntimeConfig::from_environment()` reads `SURA_BACKEND`, and the local
`sura-server` executable calls `NativeRuntime::initialize()` during startup.
The service also accepts `--backend cpu|blas`, which overrides the environment
value. Docker/Compose environment wiring is not implemented. The standalone
vendored `qwen-tts` CLI continues to select a backend through `GGML_BACKEND`
directly.

The transport-independent `ProtocolCore` is implemented in
`include/sura-server/protocol_core.hpp`. Its C++ API and default bounds are
documented in [protocol-core.md](protocol-core.md). It remains an internal
state component rather than a JSON/WebSocket interface. The local service
connects it to message parsing, queue management, and `NativeRuntime`; the
wire contract is documented separately in [websocket-protocol.md](websocket-protocol.md).

The local executable and wire contract are described in
[websocket-protocol.md](websocket-protocol.md). The protocol supports only
one configured mono 24 kHz PCM16 persona WAV and neutral profile in this phase;
model/persona discovery and audio normalization have not been implemented.

The engine initialization ABI v8 and development `qwen-tts` CLI support a
streaming decoder width cap. Use `--stream-frames 1`, `2`, `4`, or `8` with
`-o -` to select the cap. This control only changes callback streaming; it
does not change buffered WAV synthesis. Zero in `qt_init_params` preserves
the previous eight-frame cap. The local server executable accepts this as
`--stream-frames`; no environment-variable alias is implemented.

ABI v8 also adds `cpu_codec_threads`. The `qwen-tts` development CLI and local
server expose this as `--codec-threads`; zero in the ABI allocates talker and codec workers
from the process-visible physical CPU budget. Explicit positive counts override
that allocation and may exceed the budget (the engine logs this condition).
The codec now loads on a separate backend pair. Its bounded executor can
overlap decode with later talker work. Streaming callbacks run on that
executor thread for both single and batched synthesis; callbacks must be
thread safe, non-reentrant, and return promptly. Real-model checks cover
overlap timelines, queue backpressure, cancellation, multi-lane retirement,
and CPU/BLAS performance. The local WebSocket service invokes the native
streaming API. See the [streaming parallelism implementation notes](streaming-parallelism-implementation.md)
and [progress report](streaming-parallelism-progress.md) for verified results
and remaining acceptance work.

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

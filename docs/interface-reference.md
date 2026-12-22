# Runtime interface reference

This guide records settings implemented by the native runtime and local
WebSocket executable.
Project requirements and acceptance criteria remain authoritative in the
[main README](../README.md). Docker Compose wiring is not implemented.

## Runtime environment and `.env`

The native engine ABI also accepts the internal `cpu_stream_frames` init
field, exposed to the development `qwen-tts` CLI as `--stream-frames 1|2|4|8`.
It caps the streaming codec ramp while retaining the initial 1, 2, 4 sequence
up to that cap. The CLI option only affects streaming callback mode; ordinary
buffered WAV synthesis is unaffected. This is an engine/benchmark control,
not yet a server environment variable or Docker setting. Zero at the C ABI
selects the legacy cap of eight frames.

The server loads `.env` from the process working directory when present. Use
`--env-file PATH` to select another file. Only documented `SURA_*` keys are
accepted. OS environment variables override values from the file, and explicit
CLI options override both. A minimal project-root `.env` can hold local launch
settings:

```dotenv
SURA_MODELS_DIR=./models
SURA_PERSONAS_DIR=./personas
SURA_CACHE_DIR=./cache/conditioning
SURA_BACKEND=cpu
SURA_EXECUTION_MODE=overlap
SURA_THREADS=3
SURA_CODEC_THREADS=3
SURA_STREAM_FRAMES=4
SURA_SEED=-1
```

Copy [`.env.example`](../.env.example) to `.env` and adjust it for the host.
Relative paths are interpreted from the process working directory. The
`.env.example` is safe to commit; local `.env` files remain ignored.

Quick local setup and launch:

```sh
cp -n .env.example .env
./build/sura-server
```

The built-in local model/persona fallbacks also work without `.env`; the
example file is useful when you want to pin thread counts and stream width.

| Variable | Values | Default | Effect |
| --- | --- | --- | --- |
| `SURA_TALKER`, `SURA_CODEC` | File paths | automatic model-pair search | Explicit talker and codec paths; supply both or neither. |
| `SURA_MODELS_DIR` | Directory path | `/app/models` plus local search roots | Search root for the pinned model pair. |
| `SURA_PERSONAS_DIR` | Directory path | `/app/personas` plus local fallback | Persona catalog and WAV root. |
| `SURA_CACHE_DIR` | Directory path | `cache/conditioning` | Persistent conditioning cache. |
| `SURA_PERSONA_WAV` | File path | unset | Override the default persona neutral WAV. |
| `SURA_PERSONA_ID` | Nonempty ID | `default` | Configured default persona. |
| `SURA_HOST` | Address | `127.0.0.1` | Listener bind address. |
| `SURA_PORT` | `1..65535` | `1129` | Listener port. |
| `SURA_BACKEND` | `cpu`, `blas` | `cpu` | Selects qwentts backend during initialization. |
| `SURA_EXECUTION_MODE` | `overlap`, `serialized` | `overlap` | Selects overlapping or serialized talker/codec execution during initialization. |
| `SURA_REFERENCE_CONDITIONING` | `speaker-only`, `icl` | `speaker-only` | Reference audio conditioning policy. |
| `SURA_THREADS`, `SURA_CODEC_THREADS` | Nonnegative integer | `0` (automatic) | Talker and codec CPU worker overrides. |
| `SURA_SEED` | `-1` or `0..9223372036854775807` | `-1` | Default synthesis seed. Invalid nonempty values prevent startup. |
| `SURA_STREAM_FRAMES` | `1`, `2`, `4`, `8` | engine default | Streaming codec chunk width cap. |
| `SURA_MAX_AUDIO_QUEUE_BYTES` | `65536..67108864` | `1048576` | Per-connection queued audio bound. |
| `SURA_WEBSOCKET_IDLE_TIMEOUT_SECONDS` | `0..86400` | `300` | WebSocket idle timeout; zero disables it. |
| `SURA_API_KEY` | Secret string | unset | Bearer key for protected administrative APIs. |

Values are lowercase and exact. An unset or empty `SURA_BACKEND` selects
`cpu`; any other value is rejected with a configuration error. The runtime maps this
setting to qwentts' low-level `GGML_BACKEND` only during `qt_init()` and then
restores the previous process environment. CPU remains the fallback device for
operations the BLAS backend does not implement.

CLI options take precedence over OS environment variables, which take
precedence over `.env`, which takes precedence over built-in defaults.

### Administrative API authentication

Set `SURA_API_KEY` in the process environment or `.env` to protect
administrative endpoints. Generate a 256-bit random key for one server process
with `sura-server --generate-api-key`; the key is printed to stderr once and
set in that process's `SURA_API_KEY` environment. Store it in a private secret
store before restarting the service normally with `SURA_API_KEY` configured.
The generated key is not written to `.env` automatically.

Send the key using `Authorization: Bearer <key>`. A missing key configuration
or invalid/missing bearer credential denies access to protected operations.
Currently `POST /v1/cache/refresh` is protected. `/v1/info.authentication`
reports whether authentication is configured and lists protected endpoints.
Future administrative APIs must use the same bearer check. Read-only
discovery/status and synthesis endpoints remain available without this key.
`POST /v1/admin/restart` is also protected. It accepts an empty body, returns
`202` when accepted, and replaces the server process with the same executable,
arguments, and environment. It returns `409 busy` while inference or cache
maintenance is active. The gateway forwards it at `POST /api/server/restart`;
clients pass the bearer key to the gateway. Existing WebSocket connections are
closed during restart. This operation restarts current configuration; it does
not edit startup settings.
`GET /v1/settings` returns the active backend and build-selected BLAS vendor,
execution mode, model and asset paths, listener address, conditioning mode,
thread counts, stream frame width, and queue/idle limits. Authenticated
`PUT /v1/settings` accepts supported changes to these values, atomically
updates `.env` in the server working directory with mode `0600`, updates the
process environment, then schedules the safe restart. A successful response
is `202`; inference/cache maintenance in progress returns `409`.
The gateway proxies these routes at `/api/server/settings`. The browser settings
menu sends the bearer key only for that request and clears its password field
after success. These settings are restart-applied; this endpoint currently
restarts the server process after current inference and cache maintenance have
finished.

Backend and execution mode are independent. Server backend selectors are
`cpu` and `blas`; OpenBLAS, oneMKL, and BLIS are mutually exclusive build-time
vendors for the generic BLAS device, not simultaneous runtime choices. The
standalone `qwen-tts` CLI has additional vendor-checked aliases, but they are
not server backend values. Execution mode selects the engine's codec/talker
overlap (`overlap`) or synchronous codec execution (`serialized`).
The published `v0.1.2` server binary was built without BLAS and reports CPU as
its only available backend. Both execution modes remain available. See the
[release capability audit](release-backend-capabilities.md) for the exact
package inspection and build settings.
The published `v0.2.0` release provides a separate OpenBLAS build. Its archive
bundles OpenBLAS; its Debian package depends on Ubuntu's
`libopenblas0-pthread`. That launcher defaults to `blas`, and
`SURA_BACKEND=cpu` or `--backend cpu` selects CPU kernels. Release `v0.2.1`
adds the repository demo and benchmark report without changing the server
interface.

```sh
curl -X POST http://127.0.0.1:1129/v1/cache/refresh \\
  -H "Authorization: Bearer $SURA_API_KEY"
```

## HTTP API discovery, status, and asset endpoints

`GET /` returns a JSON API index so a client given only the base address can
discover the available routes. `GET /v1/info` returns current readiness and
connection/turn counts, supported routes, WebSocket subprotocol, audio/framing
format, effective configured limits, available control fields, cancellation
boundary, backend, engine version, thread settings, default persona/emotion
IDs, and server-side asset paths. `GET /v1/models` returns the selected model
pair, configured model search directory, and actual talker/codec directories.
`/v1/info.asset_paths` also reports the configured conditioning cache and
persona directories. These are server-local paths.
`GET /v1/catalog` returns the persona directory
and discovered persona/profile list. Paths are local to the server and do not
imply that clients can access the host filesystem. Automatic thread settings
are labeled `automatic`; the server does not ask clients to infer a thread
count. Dynamic responses set `Cache-Control: no-store`.

`GET /health/live` returns `200` while the process can answer requests.
`GET /health/ready` returns `200` when synthesis is ready and `503` otherwise.
`/v1/debug` is an opt-in WebSocket monitor using subprotocol `sura.debug.v1`;
it streams active-turn text and generation metrics only while a monitor is
connected. Text is not persisted, and this unauthenticated endpoint should stay
on loopback or a trusted private network.

The synthesis WebSocket supports an ordered `silence` control with
`turn_id` and integer `duration_ms` (1–60,000). It flushes earlier buffered
text, inserts zero-valued 24 kHz mono PCM16 audio into the same turn, and
continues with later text. `/v1/info` advertises its limit and the
`silence_inserted` boundary event. See the [WebSocket protocol guide](websocket-protocol.md)
for message ordering and frame details.
`GET /v1/cache/status` reports the latest conditioning refresh job.
An empty `POST /v1/cache/refresh` rescans personas and regenerates conditioning
for all profiles. It returns `202` with a job ID; poll the status endpoint.
It returns `409` if inference or another refresh is active, and `503` if the
server is not ready.
All HTTP API paths are on the configured host and port; see the
[protocol guide](websocket-protocol.md) for response schemas.

## Local WebSocket executable

Build dependencies and exact CMake targets are listed in
[build-and-packaging.md](build-and-packaging.md). The executable's current
command line is:

| Option | Required | Default | Effect |
| --- | --- | --- | --- |
| `--env-file FILE` | No | `.env` in working directory when present | Load supported `SURA_*` defaults from an alternate dotenv file. |
| `--talker FILE` | No* | — | Explicit talker GGUF path. Must be paired with `--codec`. |
| `--codec FILE` | No* | — | Explicit 12 Hz codec GGUF path. Must be paired with `--talker`. |
| `--models-dir DIR` | No* | `/app/models` | Search for the pinned local Base Q4_K_M pair when explicit model paths are omitted. Local development also checks `./models` and `../../models`. Never downloads during startup. |
| `--persona-wav FILE` | No* | — | Explicit mono 24 kHz signed PCM16 WAV, at most 20 MiB. |
| `--persona-id ID` | No | `default` | Default persona ID used when a turn omits `persona_id`, and neutral fallback source. |
| `--personas-dir DIR` | No | `/app/personas` | Root `catalog.json` plus persona folders containing profile WAVs and optional transcript manifests. |
| `--cache-dir DIR` | No | `cache/conditioning` | Persistent extracted voice-conditioning cache directory, relative to the process working directory. |
| `--host ADDRESS` | No | `127.0.0.1` | Listener bind address. Binding `0.0.0.0` must be limited to a trusted private network. |
| `--port PORT` | No | `1129` | TCP port in `1..65535`. |
| `--backend cpu\|blas` | No | `SURA_BACKEND` or `cpu` | Backend for the native runtime. |
| `--execution-mode overlap\|serialized` | No | `SURA_EXECUTION_MODE` or `overlap` | Select overlapping or serialized talker/codec execution, independently of the selected backend. |
| `--reference-conditioning speaker-only\|icl` | No | `speaker-only` | `speaker-only` sends the profile speaker embedding without its transcript or RVQ codes. `icl` sends both codes and matching transcript when available. `/v1/info` reports the active mode. |
| `--threads N` | No | Automatic | Explicit talker worker count; `0` keeps automatic selection. |
| `--codec-threads N` | No | Automatic | Explicit codec worker count; `0` keeps automatic selection. |
| `--stream-frames N` | No | Engine default (`8`) | Streaming chunk cap: `1`, `2`, `4`, or `8`. |
| `--max-audio-queue-bytes N` | No | `1048576` | Maximum queued binary audio bytes per connection, including SURA frame headers; allowed range `65536..67108864`. |
| `--websocket-idle-timeout-seconds N` | No | `300` | WebSocket idle timeout; `0` disables it, maximum `86400`. |
| `--help` | No | — | Print command-line help. |

Set `SURA_SEED` in the environment or `.env` before startup.
`GET /v1/info` reports `turn_options.default_seed`. A WebSocket
`start` with `"seed":41` overrides it for that turn. Each text segment
starts with the same fixed seed, or a fresh random seed when set to `-1`.
`turn_accepted.seed` echoes the setting. In random mode the chosen random
numbers are private to the engine. See the [WebSocket controls](websocket-protocol.md#client-controls)
for validation and examples.

Each WebSocket `start` may include `delivery_mode: "dialogue"` or
`delivery_mode: "realtime"`; omission selects `dialogue`. The successful
`turn_accepted` event reports the selected mode. Dialogue mode buffers at most
1 MiB of each native text segment before releasing its audio frames, then
reports `segment_ready`. Realtime mode preserves chunk-as-produced delivery.
See the [protocol guide](websocket-protocol.md) for ordering, segment
boundaries, errors, and cancellation behavior.

For `*` model options, provide both explicit model files or omit both to search
for the pinned local pair. If `--persona-wav` is supplied, it configures the
default persona's neutral profile. Otherwise the server discovers persona
folders under `--personas-dir`; every persona must contain `neutral.wav`.
WAV stems must appear in root `catalog.json`'s `emotion_ids`. Each persona may
provide `reference_texts.json`, mapping WAV stems to transcript strings;
matching sibling `.txt` files are supported when a manifest entry is absent.
If a known persona lacks the requested catalog profile, the server uses the
default persona's neutral profile. Unknown persona and catalog emotion IDs are errors. With
missing assets, the listener starts in `not_ready` state. Startup never
downloads model files. When `/app/personas` is absent, local development also
checks `./personas` and `../personas`.

Start the local service with configured paths, or let it use compatible files
already present in its default asset directories:

```sh
./build/sura-server --talker "$TALKER" --codec "$CODEC" \
  --persona-wav "$PERSONA_WAV" --persona-id default \
  --host 127.0.0.1 --port 1129
```

```sh
./build/sura-server
```

If the files cannot be loaded, the process still opens the listener in
`not_ready` state. It does not download assets. The WebSocket path, required
subprotocol, events, input limits, and binary audio layout are in
[websocket-protocol.md](websocket-protocol.md).

## Explicit model setup command

The repository includes an explicit downloader for the supported 0.6B Base
Q4_K_M pair. It is not run by server startup:

```sh
tools/download-default-model.sh --models-dir /app/models
```

The script pins the Hugging Face repository and commit, downloads only the exact
talker and tokenizer files, resumes `.partial` files, validates their expected
sizes, SHA-256 digests, and `GGUF` magic, then atomically publishes them. It
reuses and verifies an already-present pair without network access. The default
destination is `./models`. It requires `curl`, `sha256sum`, and `od`.
The pinned source, exact files, and integrity values are recorded in
[`asset-operations.md`](asset-operations.md). This operation does not choose
models for the server; pass the resulting paths through `--talker` and
`--codec` as usual.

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
[websocket-protocol.md](websocket-protocol.md). WebSocket v1 supports ordered
mid-turn persona/emotion changes through a `profile` control. It flushes prior
buffered text with the old profile and switches at the next segment boundary;
unavailable profile pairs are rejected.
Persona profiles are discovered from `--personas-dir` and validated against
its `catalog.json`; per-persona `reference_texts.json` manifests and optional
sibling `.txt` transcripts are supported. The WAV reader still accepts only mono 24 kHz PCM16
files and does not downmix or resample. The default `speaker-only` mode uses
the cached speaker embedding and omits the profile transcript and RVQ codes
from generation. Explicit `icl` mode passes cached RVQ codes with their
matching transcript when available. Client tools that check transcripts must
also verify `/v1/info.runtime.reference_conditioning`; older servers do not
report the setting and must not be treated as speaker-only.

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

## Optional development WebRTC gateway

Run `python tools/webrtc-gateway.py` after starting `sura-server`. The gateway
defaults to `127.0.0.1:1221` and upstream
`ws://127.0.0.1:1129/v1/tts`; `--host`, `--port`, and `--sura-url` override
these values. The gateway stores conversations in SQLite at
`~/.local/share/sura-server/webrtc-conversations.sqlite3`; use
`--conversation-db PATH` to choose another file. It creates a named conversation
on first startup and restores the current one on later starts. An optional
`--conversation-file PATH.json` imports a version 1 conversation only when the
database has no conversations. The gateway has optional dependencies and does
not change the C++ service runtime.

- `GET /api/catalog` proxies the upstream server's `/v1/catalog` for the local
  browser page. Persona and profile selects contain only IDs in that response.
- `GET /api/info` proxies `/v1/info` so the Server settings panel can show live
  runtime and asset configuration.
- `GET /api/server/settings` returns the settings exposed by `sura-server`,
  including backend, execution mode, threads, stream frame width, model/asset
  paths, conditioning, listener address, and queue limits. Authenticated
  `PUT /api/server/settings` accepts supported changes and forwards them to
  `sura-server`; on acceptance the server writes `.env` in its working
  directory, updates its environment, and safely restarts. The server window
  offers both CPU overlap and CPU serialized execution modes; this is separate
  from selecting CPU or the build's BLAS backend.
- `POST /api/server/restart` forwards an authenticated restart request with the
  current settings. The server refuses while inference or cache maintenance is
  active and closes existing WebSocket connections during replacement.
- `POST /api/database/open` accepts multipart field `database` with a Sura
  conversation SQLite file up to 64 MiB. The gateway validates and copies it
  into its private SQLite import directory, then switches the active store.
  With the default `--conversation-db` behavior this selection is remembered
  across gateway restarts. A custom `--conversation-db` launch option remains
  authoritative on the next restart.
- `GET /api/sessions/{session_id}/audio.wav` returns the last completed turn's
  original 24 kHz mono PCM16 audio as a WAV file, captured for the full completed
  turn in gateway memory. The WebRTC status event reports
  `audio_export_available`. The page's Save
  conversation WAV action downloads the file and adds an in-session audio
  message with seek, volume, speed, and another Save WAV control.
- `GET /api/conversation` returns the active saved conversation.
  `GET /api/current` is an alias.
- `GET /api/conversations` lists saved names, IDs, edit timestamps, and message
  counts. `POST /api/conversations` with `{"name":"…"}` creates and selects
  an empty conversation. Duplicate names are rejected. The page
  autosaves content and name changes, and imports/exports JSON and HTML. The
  composer is a single compact row aligned to the top bar's content width:
  speaker selection and conversation
  playback are on the left of the message field, and Send is on the right.
  The speaker button opens a menu to select persona and emotion. The composer
  has Play/Stop controls for the full conversation, while each
  message can be played as its own one-message turn; its Play control changes
  to Stop while that message is active, so a long message can be interrupted.
  A click on Send adds a
  message with no pause after it; holding Send sets that message's pause to the
  hold duration (up to 60 seconds); a small live hint shows the duration while
  holding. The pause remains editable from the
  message's information button or edit menu. Incoming captions highlight the
  matching chat message and appear in the Messages log. The compact top bar has
  clickable Status, Messages, and Server settings buttons; history, files, and
  the conversation default pause are in the hamburger menu. Server settings
  show the live backend, execution mode, thread counts, and asset paths. The
  server settings window lets an authenticated user change supported runtime
  settings and applies them through a safe server restart. The page can choose
  dialogue or realtime delivery per turn.
  Pause fields hide number spinners, offer 50 ms suggestions, and accept typed
  custom millisecond values. Click the conversation title to
  rename it. Each message has an information button for pause settings and an
  ellipsis/right-click menu for editing, inserting before or after, and
  deleting.
- `POST /api/current/activate` accepts `{"id":"…"}` to select a saved
  conversation. `PUT /api/current` saves its name, default silence, and message
  list. `GET /api/conversations/{id}` reads a saved conversation.
- `POST /api/current/messages` appends one persona-tagged message to the
  currently selected conversation. For example:

  ```sh
  curl -X POST http://127.0.0.1:1221/api/current/messages \
    -H 'Content-Type: application/json' \
    -d '{"persona_id":"default","emotion_id":"neutral","text":"Hello from a script."}'
  ```

  The page checks for external additions and displays them automatically. This
  API targets the one globally selected conversation in this local gateway.
  Browser autosaves include the last edited timestamp; stale writes are
  rejected so simultaneous API messages are not overwritten.
- `POST /offer` with an empty body creates a WebRTC session and returns its
  `session_id` plus SDP offer. `POST /answer` accepts
  `{"session_id":"…","type":"answer","sdp":"…"}`. The gateway offers
  first to avoid Firefox's non-trickle mDNS candidate timing issue.
- The `sura-control` data channel accepts
  `{"type":"conversation","messages":[{"persona_id":"default","emotion_id":"neutral","text":"Hello.","silence_ms":null}],"default_silence_ms":650}`.
  Each message selects a catalog persona/profile, text, and optional silence
  after that message. `null` silence inherits the conversation default. An
  optional `delivery_mode` selects `dialogue` (default) or `realtime` for the
  turn. A
  conversation is limited to 32 messages, 48 KiB of total text, and 16 KiB per
  message. Blank-line separators are normalized and each message is flushed as
  a dialogue segment.
  The default silence is 650 ms and per-message/default values accept 0–60,000
  ms. One conversation can be active at a time; the same peer can submit
  another after completion. Normal completion sends upstream `end`; the
  composer Stop button sends `cancel` because `end` completes queued input
  rather than interrupting it. The legacy single-line `synthesize` control
  and `{ "type":"cancel" }` are also accepted.
  The page pauses local playback immediately on Stop and stays busy until a
  terminal gateway status arrives; native inference may need to return before
  upstream cancellation completes.
- Captions, segment audio receipt counts, status, errors, and binary 24 kHz mono
  PCM blocks return on the ordered data channel. The browser AudioWorklet
  renders audio and message cues on a shared sample clock. The upstream server
  continues to own inference admission, profile validation, synthesis, and
  cancellation behavior.

Keep the gateway on loopback. It has no authentication, TLS configuration,
TURN service, or public-network hardening.

## Developer builds

Set the CMake cache option `SURA_COMPILER` to `gcc` or `clang` for
native builds. An empty value leaves compiler selection to CMake as before.
Specify this option on the first configure in a build directory. An explicit
CMake compiler or `CC` and `CXX` pair must match the requested family.
The `release-gcc` and `release-clang` presets set this option and use
separate build directories. See [compiler selection](build-and-packaging.md#choose-gcc-or-clang).

The [contributor guide](../CONTRIBUTING.md) covers Ninja presets, which use
`SURA_ENABLE_BLAS=OFF` for model-free CI. Standard CMake builds retain their
existing BLAS default. The optional CMake cache entry `SURA_DIAGNOSTIC`
accepts an empty string (default), `address`, `undefined`, `thread`, `coverage`
or `profile`. It selects instrumentation for project targets at compile time.
The executable reads no additional environment variables for these checks.
See the [quality guide](development/quality.md) for tool targets.

Benchmark artifact tools are separate from the server runtime.
`python3 tools/benchmark-bundle.py verify RUN` validates the local artifact
checksums and portable report links. `export RUN --archive FILE.zip` creates
a new verified archive and SHA-256 sidecar without uploading it. See the
[bundle layout and distribution procedure](../benchmarks/README.md).

`python3 tools/source-archive.py --ref COMMIT --output FILE.tar.gz` exports
the selected committed C++ source revision, validates its contents and writes
a checksum. `--verify-only --output FILE.tar.gz` validates an existing archive.
It never includes uncommitted edits or publishes a release. See the
[first-release procedure](first-release.md).

## Linux launcher setup

`tools/linux-launcher.sh` uses `~/models` and `~/personas` as asset defaults.
After a source Release build it runs `build/release/sura-server`. In the Linux
release archive it is installed as `sura-server` beside `bin/sura-server`.
The release archive targets Ubuntu 24.04 x86_64 and glibc 2.39 or newer; it
contains non-glibc runtime libraries, licenses, and the offline default
persona. Model weights are not included. The current release is
[`v0.1.2`](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.2),
available as a tar archive or Debian package.

| Launcher option | Behavior |
| --- | --- |
| `--models-dir DIR` | Select model directory. |
| `--personas-dir DIR` | Select persona catalog directory. |
| `--talker FILE`, `--codec FILE` | Select an explicit GGUF pair. |
| `--persona-wav FILE`, `--persona-id ID` | Select reference/default persona. |
| `--seed N` | Set exported `SURA_SEED`, default -1. This is a launcher flag. |
| `--setup-only` | Save setup without loading the engine. |
| `--no-prompt` | Fail on missing or invalid required settings. |
| `--download-models` | Opt into fetching/verifying the pinned default GGUF pair. |
| `--cache-dir DIR` | Select the conditioning cache for this invocation. |
| `--clear-cache` | Remove generated conditioning cache files and exit. |
| `--reset-config` | Remove saved per-user .env and exit. |
| `--fresh-start` | Clear cache and saved setup, then continue startup. |
| `--uninstall` | Remove app, saved setup, cache, command link and installer PATH block. Keep model/persona data. |
| `--uninstall --remove-models` | Also request deletion of the configured model directory. |
| `--uninstall --remove-personas` | Also request deletion of the configured persona directory. |
| `--uninstall --yes` | Skip confirmation for requested data removal; use with care. |

The launcher `--uninstall` command applies to per-user installs. For a Debian
package, use `sudo apt remove sura-server` so the package manager removes the
system files. User models, personas, configuration and cache remain.

CLI setup values override environment, saved setup and default paths.
The launcher exports resolved settings to its child process and saves them in
`$XDG_CONFIG_HOME/sura-server/.env`, default `~/.config/sura-server/.env`.
The cache uses `XDG_CACHE_HOME` with the HOME fallback. It does not modify
the parent shell or global OS environment. See the [complete startup contract](linux-launcher.md)
for layout, validation, file precedence and native CLI distinctions.

The launcher is installed by `tools/install-linux.sh [--build-dir DIR]
[--prefix DIR] [--no-path-update]`. Default program files are under
`~/.local/lib/sura-server` with a command link in `~/.local/bin`.
Missing default persona files are copied offline into `SURA_PERSONAS_DIR`
or `~/personas`. Existing files are preserved. Source-build installations
still require the runtime dependencies of their compiled binary. Release
archive installations use the bundled project libraries and still require
the operating system's glibc and standard C/C++ runtime. See the
[installation, download and maintenance contract](linux-launcher.md) and the
[release guide](first-release.md).

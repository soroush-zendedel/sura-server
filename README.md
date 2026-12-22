# `sura-server`: standalone Qwen inference service

**Native Linux preview.** A standalone Linux C++17 CPU Qwen service with
WebSocket speech, persona conditioning and local administration. The native
runtime and model-free tests work without the parent Python application.
Models are provisioned separately. Docker/Compose are placeholders, and
Sura-client integration remains incomplete.

Project-owned code uses [Apache-2.0](LICENSE). Vendored dependencies and the
[bundled voice](personas/default/LICENSE.md) retain their separate terms.
See the [first-release guide](docs/first-release.md) for scope, source
packaging and verification. This README is the architecture and product
requirements source of truth.

## Explore the demo

Hear a generated conversation while following the CPU thread activity that
produced it. The [interactive benchmark page](https://htmlpreview.github.io/?https://github.com/soroush-zendedel/sura-server/blob/main/demo/full-benchmark.html) brings
together conversation audio, speaker and silence timing, thread charts with
full-screen controls, and per-line TTFA and synthesis measurements.
Its chart cursor scales to the audio duration so the visual replay ends with
the sound. The preview opens through HTML Preview; GitHub's normal file view
shows the HTML source and does not run its JavaScript. You can also open the
HTML from a local checkout. The
[Markdown comparison report](demo/full-benchmark.md) and direct audio links
are available below.

The project publishes Ubuntu 24.04 x86_64 Linux binary packages. The tar
archive bundles the executable, launcher, installer, runtime libraries,
license notices and offline default persona. A Debian `.deb` is also
available; install it with `sudo apt install ./sura-server_0.1.2_amd64.deb`
and remove it with `sudo apt remove sura-server`. Model weights are not
included. The current release is
[`v0.2.0`](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.2.0),
named `yalda-midnight`; it provides CPU and OpenBLAS Linux archives and Debian
packages. The OpenBLAS archive bundles its runtime; its `.deb` asks APT for
`libopenblas0-pthread`. The next release is tag `v0.2.1`, titled
`yalda-then-morning`, and adds the tracked conversation demo and interactive
benchmark report described below. oneMKL and BLIS remain separate builds.
The initial Yalda prerelease is also available.
See the [release guide](docs/first-release.md).

## Listen to demo samples

[▶ CPU 2+2 conversation (39.6 s)](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/media/bus-stop-conversation.wav) · [▶ CPU 6+6 conversation (39.6 s)](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/media/bus-stop-cpu-6x6.wav) · [▶ OpenBLAS 6+6 conversation (40.4 s)](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/media/bus-stop-openblas-6x6.wav)

[▶ One-speaker CPU 1+1 serialized sample (3.9 s)](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/media/one-speaker-cpu-1x1-serialized.wav)
 · [▶ One-speaker OpenBLAS 1+1 serialized sample (3.9 s)](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/media/one-speaker-openblas-1x1-serialized.wav)

The man is synthesized from one Persian-language reference recording of
project author Soroush Zendedel; that original recording is not included here.
The woman uses a reference voice from the upstream
[`emotional_wavs` demo assets](https://github.com/KoljaB/RealtimeTTS/tree/master/tests/emotional_wavs);
the source WAVs are also not redistributed. See the
[voice and licensing note](demo/README.md#third-party-reference-voice).

Find the [demo and run instructions](demo/README.md), with benchmark reports
for [CPU 2+2](demo/benchmarks/bus-stop-cpu-2x2.md),
[CPU 6+6](demo/benchmarks/bus-stop-cpu-6x6.md), and
[OpenBLAS 6+6](demo/benchmarks/bus-stop-openblas-6x6.md), plus the
[one-speaker CPU serialized run](demo/benchmarks/one-speaker-cpu-1x1-serialized.md) and
[one-speaker OpenBLAS serialized run](demo/benchmarks/one-speaker-openblas-1x1-serialized.md).
The [full comparison report](demo/full-benchmark.md) includes playback links,
server and standalone benchmark results, and CPU thread charts for all five
saved runs. See the interactive page described above for linked playback and
full-screen chart controls.

## Start here

- [Build and test without weights](CONTRIBUTING.md) or follow the [native setup](docs/build-and-packaging.md).
- [Choose GCC or Clang for a native build](docs/build-and-packaging.md#choose-gcc-or-clang).
- [Run the CPU overlap and OpenBLAS overlap conversation demos](demo/README.md).
- [Configure the service](docs/interface-reference.md) and [send a turn](docs/websocket-protocol.md).
- [Find a component](src/README.md), [trace a request](docs/architecture/overview.md) or [run quality checks](docs/development/quality.md).
- [Review design decisions](docs/decisions/README.md) and [maintenance verification](docs/code-quality-and-maintainability-plan.md).
- [Released binary backend capability audit](docs/release-backend-capabilities.md).
- [Rust server experiment](docs/rust-server-experiment.md) records the paused prototype and future work.
- Read the [security boundaries](SECURITY.md) before connecting other services.
- Check the [dependency inventory](docs/development/dependencies.md) and [changelog](CHANGELOG.md).

## Native preview quick start

On Ubuntu 24.04, install the source-build prerequisites and run the model-free
checks. These commands do not download model weights.

```sh
sudo apt install build-essential cmake ninja-build libboost-system-dev libboost-json-dev python3
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
build/release/sura-server --help
```

For speech generation, follow [model setup](docs/build-and-packaging.md) and
the [interface reference](docs/interface-reference.md). Keep the listener on
loopback or a trusted private network as described in [SECURITY](SECURITY.md).

## Project layout

```text
sura-server/
  AGENTS.md
  README.md
  CMakeLists.txt
  Dockerfile
  compose.yaml
  src/                 # C++ service and qwentts adapter
  include/             # Public server headers
  tests/               # Protocol and runtime tests
  docs/                # Authoritative design, interface, plans, and results
  benchmarks/          # Tracked summaries and local portable bundles
  tools/               # Benchmark, verification and source export tools
  third_party/
    qwentts.cpp/        # Customized engine based on the pinned upstream snapshot
```

Each project-owned source directory has a short README describing its role;
the [documentation map](docs/README.md) organizes the detailed guides by task.

The `qwentts.cpp` tree under `third_party/` is based on upstream revision
`b91bca43f9adc5df839161ce4c88b0f6743b27ff`, with project-owned engine changes
tracked in this repository. It is a customized engine baseline, not a pristine
copy of upstream. Its Git metadata is removed to keep the project checkout
small; preserve the upstream base revision, license, and local engine changes
when updating it. Only the CPU inference core and its directly needed source
are retained. CUDA, Vulkan, SYCL, Metal, GPU build scripts, upstream demo
server, model conversion/download utilities, sample voice assets, and
GPU-specific test logs are excluded. The matching `ggml` CPU source is
vendored under `third_party/qwentts.cpp/ggml` at revision
`c044c6f03892f9d5e98213b05f8afea1f8b0d3c9`. The native runtime core and local
WebSocket process are implemented; deployment files are still placeholders.

## Build and runtime artifact goal

Build in dependency order: compile CPU-only `ggml`, link `qwentts.cpp` against
it, then link the `sura-server` executable against the engine. Keep generated
build products in ignored build or staging directories rather than mixing them
with vendored source. For local development, each stage must make its outputs
available to the next. For deployment, package the server executable and all
required native runtime libraries together in the Docker runtime image so it
can run without source code or a compiler. Do not commit generated binaries to
the source tree; reproducible builds from pinned sources remain authoritative.

## Project goal

Build `sura-server` as a standalone, CPU-only C++ Docker service around the
existing `qwentts.cpp` Qwen3-TTS inference engine. The client application is
named `sura`. It connects to `sura-server`, sends text and turn controls, and
receives audio to play, save, or forward using host capabilities.

The current customized `qwentts.cpp` tree is the engine baseline for this
service, including its existing CPU execution overlap and other local
optimizations. Preserve those changes. The C++ service should use the engine's
public API wherever practical, but engine changes are allowed when needed for
functionality, performance, concurrency, or architectural improvements. The
service migration must not revert to the serialized upstream behavior, replace
the customized engine with an unmodified upstream copy, or disable or weaken
its CPU overlap mechanisms. Justify and document each future engine change,
then validate it with relevant regression tests and performance benchmarks.

This document combines the architecture, current Sura behavior, feature parity
goals, protocol direction, Docker design, implementation phases, and acceptance
criteria. It is the single source of truth for `sura-server`. Root
`AGENTS.md` still governs work in a parent Sura checkout. This project’s
[`AGENTS.md`](AGENTS.md) adds server-specific rules.

For a beginner-friendly explanation of CMake, native dependencies, linking,
and the intended Docker build, see [`docs/build-and-packaging.md`](docs/build-and-packaging.md).
For a map of the documentation set and which guides cover each topic, see
[`docs/README.md`](docs/README.md).
For short explanations of audio frames and inference measurements, see
[`docs/quick-notes.md`](docs/quick-notes.md). This knowledge base may grow over
time; project requirements remain authoritative in this README.
For a source-based inventory of the native engine API, its controls, limits,
and integration needs, see [`docs/qwentts-capabilities.md`](docs/qwentts-capabilities.md).
For the resource-limit audit across `qwentts.cpp` and CPU `ggml`, including
which budgets belong to the engine, server, or Docker, see
[`docs/native-resource-audit.md`](docs/native-resource-audit.md).
For the earlier Sura CPU runtime's codec-thread and stream-frame settings, and
the work needed before they could be supported here, see
[`docs/optional-performance-controls.md`](docs/optional-performance-controls.md).
For a source-based design and implementation sequence for separate talker and
codec workers and configurable stream chunk widths, see
[`docs/streaming-parallelism-design.md`](docs/streaming-parallelism-design.md).
For ready-to-run local C++ backend, streaming, and optional Sura comparison
benchmarks, see the [benchmark tools guide](tools/README.md). The measured
backend results are summarized in
[`docs/backend-benchmarks.md`](docs/backend-benchmarks.md).
For BLIS build, runtime validation, benchmark integration, and the remaining
acceptance checklist, see [`docs/blis-backend-plan.md`](docs/blis-backend-plan.md).

For source-reviewed performance opportunities and a recommended benchmark
order, see [`docs/performance-review.md`](docs/performance-review.md).
For implemented runtime environment settings and their current integration
state, see [`docs/interface-reference.md`](docs/interface-reference.md).
For the investigation of reference-transcript echoing in generated speech and
the speaker-only default that prevents reference text from entering the prompt,
see
[`docs/reference-transcript-echoing-report.md`](docs/reference-transcript-echoing-report.md).
For the implemented transport-independent turn-state component and its
current bounds, see [`docs/protocol-core.md`](docs/protocol-core.md).
For WebSocket v1 messages, binary audio framing, limits, and current asset
constraints, see [`docs/websocket-protocol.md`](docs/websocket-protocol.md).
For a configurable WebSocket client that tests multi-profile turns and writes
WAV output, see the
[profile-switch test guide](tools/README.md#test-ordered-persona-and-emotion-changes).
The client also supports inserting and validating silence intervals.
For a complete Sura neutral-to-emotional story sample that saves WAV output,
see the [one-minute conversation guide](tools/README.md#generate-a-one-minute-sura-story-sample).
For the implemented ordered persona/emotion profile changes during a live turn
and their remaining acceptance work, see
[`docs/mid-turn-profile-switching-plan.md`](docs/mid-turn-profile-switching-plan.md).
For planned future MCP discovery/tool exposure, see
[`docs/mcp-integration-plan.md`](docs/mcp-integration-plan.md). The current
service is an HTTP/WebSocket API and does not implement MCP.
For local real-time listening, see
[`docs/realtime-playback-plan.md`](docs/realtime-playback-plan.md), which
now records the implemented Python playback client over the current WebSocket
PCM API and the local WebRTC gateway prototype. Run
`python3 tools/realtime-playback.py --help` for playback options; setup and
dialogue-listening examples are in [`tools/README.md`](tools/README.md).
An optional local WebRTC development gateway bridges that same WebSocket API
to browser RTP audio and data-channel captions. Its local conversation page
loads the server's persona/profile catalog and supports sequential
multi-speaker lines over one peer session, highlighting the active dialogue
message inline as its audio segment arrives and allowing individual messages
to be played alone. Its relationship to the server
protocol, autosaved named conversations, the local HTTP message API, JSON
import/export, setup, and prototype limits are
documented in [`docs/webrtc-gateway.md`](docs/webrtc-gateway.md); it is not
part of the server runtime or production interface.
For the original audio-gap diagnosis and the reason dialogue delivery was
added, see
[`docs/realtime-playback-buffering-issue.md`](docs/realtime-playback-buffering-issue.md).
User-reported listening and operational observations are recorded separately
in [`docs/noticed-observations.md`](docs/noticed-observations.md).
The implementation and protocol contract for dialogue delivery by default,
with current chunk streaming retained as an explicit `realtime` mode, are
documented in [`docs/dialogue-delivery-mode-plan.md`](docs/dialogue-delivery-mode-plan.md)
and [`docs/websocket-protocol.md`](docs/websocket-protocol.md). Model-backed
protocol checks passed; physical-device playback continuity remains dependent
on the user's playback environment and generation timing.

## Runtime baseline and dependency chain

The behavior being carried forward currently runs in one process: a
client-facing WebSocket service manages sessions and turns while a native Qwen
runtime generates audio. `realtimetts-qwen-native-cpu==0.4.2` is the Python
binding used by that baseline and bundles the native CPU libraries for
`qwentts.cpp`. This background explains the required behavior; the new project
must be independently buildable and must not import or depend on the existing
Sura Python application.

```text
Sura client and current WebSocket service
    ├── configuration, turn handling, queues, output and WAV writing
    └── native Qwen binding
          └── qwentts.cpp CPU libraries
                └── talker GGUF + tokenizer/codec GGUF
```

`qwentts.cpp` is a C++17 Qwen3-TTS inference engine. Its project documents a
public C ABI, streaming synthesis, audio output, and voice-reference
extraction. The native engine performs inference; a C++ server can call it
directly without a Python, Rust, or Go binding layer. Model weights and persona
recordings are separate from the Python wheel and native engine libraries.

Engine references: [`qwentts.cpp`](https://github.com/KoljaB/qwentts.cpp) and
the [`realtimetts-qwen-native` binding distribution](https://github.com/KoljaB/realtimetts-qwen-native).

## Current Sura features to preserve

The first `sura-server` release should preserve capabilities Sura currently
uses. Any intentional behavior change requires an explicit product decision
and documentation.

### Model/runtime behavior

- Load a Qwen3-TTS Base GGUF talker and a separate 12 Hz tokenizer/codec GGUF.
- Validate model files and use the CPU-only native runtime.
- Load one model context and keep it resident for the service lifetime.
- Configure talker CPU threads, codec CPU threads, and stream-frame cadence.
- Select inference workers from available physical CPU cores only, excluding
  SMT/hyperthread siblings. Respect the container's effective CPU allocation
  and any cpuset restriction; expose an explicit override and report the
  selected physical cores. The exact quota-to-core policy remains open until
  implemented and benchmarked.
- Serialize inference across WebSocket connections initially. Return a clear
  `busy` response when the runtime is occupied; do not build an unbounded queue.
- Preserve native defaults for sampling unless a future user-facing setting is
  designed and documented.

### Persona and voice conditioning

- Discover persona folders beneath the configured persona root. Use its
  `catalog.json` as the valid emotion ID list and match each ID to that
  persona's WAV profile when present.
- Capture the initial `persona_id` and `emotion_id` at turn start. A `profile`
  control can switch to another validated persona/emotion pair without ending
  the turn. Flush preceding text with the old profile and apply the new profile
  only to subsequent text; finish an active native segment before switching.
- Accept an ordered `silence` turn control with a bounded millisecond duration.
  Flush preceding text, append zero-valued PCM audio in the same turn, and
  continue later text without ending the turn.
- The intended user-visible result is audio whose delivery reflects the
  selected emotion. Emotion IDs are reference-profile selectors, not native
  instruction tokens; audible fidelity must be verified with model-backed
  listening checks for each supported profile before it is claimed as a
  guarantee.
- Decode references, downmix to mono, and resample to 24 kHz before extracting
  speaker and codec conditioning.
- Use speaker-only voice conditioning by default so reference transcript text
  is not included in the generation prompt. Allow explicit ICL conditioning
  with `--reference-conditioning icl`; that mode uses a matching per-persona
  `reference_texts.json` entry or sibling `.txt` transcript together with
  cached RVQ codes. The selected mode is reported by `/v1/info`.
- Cache extracted `.spk` and `.rvq` conditioning. The current cache key
  includes reference audio hash and file signature, talker/codec signatures,
  runtime version, codebook count, and cache format version.
- Reuse valid cache entries, regenerate stale or invalid entries, and treat
  inability to persist cache data as an optimization failure rather than a
  synthesis failure.
- Require a neutral reference per persona. If a known persona lacks the
  selected profile, fall back to the configured default persona's neutral WAV.
- Preserve transcript privacy and keep personal/local recordings out of image
  builds and source archives unless explicitly selected.

The tested Base runtime reports no instruction channel. In the current
implementation, emotion selection conditions each segment with the active
emotion-specific WAV and its reference text. A missing profile at `start`
falls back to the configured default persona's neutral WAV, so clients should
consult `/v1/catalog` and pick an available profile. Mid-turn `profile`
changes reject unavailable explicit pairs rather than silently falling back.
The output's audible emotional fidelity remains unverified; model-backed
listening acceptance must confirm it before it is described as guaranteed.

### Streaming, turn control, and output

- Segment text into paragraphs by default, with sentence segmentation as the
  configurable alternative. Split oversized segments at word boundaries where
  possible.
- Support dialogue delivery by default: finish each flushed text segment
  before sending that segment's audio. Preserve chunk-as-produced delivery as
  an explicit `realtime` mode for systems prioritizing first-audio latency.
  Neither mode may buffer without a bound, and dialogue mode must state the
  wait/continuity tradeoff between segments.
- Keep network I/O responsive while native generation runs. Run native work
  through an appropriate worker/thread boundary so turn controls and client
  messages continue to be processed.
- Return mono, 24 kHz, signed 16-bit little-endian PCM frames to the client.
- Support unique turn IDs and explicit `start`, `text`, `end`, `stop/cancel`,
  and complete-text synthesis requests.
- Serve `GET /v1/info` for runtime status and supported client options, plus
  `GET /v1/catalog` for catalog-approved emotion IDs and persona reference
  profiles available on this server.
- Provide a bounded maintenance operation to rescan persona files and refresh
  persisted conditioning, with progress/status discovery and inference
  exclusion while native extraction runs.
- Provide opt-in live turn diagnostics that capture submitted text and audio
  progress only while a debug client is connected, without persistent logs.
- Bound text and audio queues and reject or stop turns that exceed configured
  buffering limits.
- Ensure audio for a cancelled turn cannot be emitted after a successful
  cancellation acknowledgement.
- Allow audio to be assembled as WAV by `sura`; a server-generated WAV response
  can be added as an alternate file-oriented mode.

The current native generator observes cancellation at frame/segment
boundaries; it may finish work in an active native call before returning.
Sura waits for worker completion, clears queued input/output, and fences
pending audio before acknowledging stop. Do not promise immediate interruption
of CPU work unless the pinned `qwentts.cpp` API is proven to provide it.

### Existing public Sura behavior

Sura's current public WebSocket connection starts idle and remains open while
waiting for turns. It validates turn IDs, rejects reused IDs per connection,
reports lifecycle/errors and persona fallback, and optionally writes a WAV for
a one-shot or requested turn. Partial WAV output is discarded on cancellation
or synthesis failure. Sura's CLI also supports direct text, text-file input,
and explicitly configured LLM prompt adapters. Prompt adapters are optional
and do not belong in `sura-server`.

The existing public Sura protocol may remain for external LLM clients, but it
is separate from the private `sura`-to-`sura-server` WebSocket contract. Decide
compatibility scope before implementation; do not conflate the two protocols.

## Responsibilities and runtime shape

```text
Host devices and applications
          │
          ▼
      sura client
          │ private WebSocket: turn controls, text, audio
          ▼
   sura-server (Docker, CPU-only)
          │ direct C++ API calls
          ▼
     qwentts.cpp
          │
          ▼
    GGUF models + personas
```

### `sura-server`

- Loads model files once, verifies runtime readiness, and owns persona
  conditioning and inference turn state.
- Accepts text incrementally and returns generated audio according to the
  selected dialogue or realtime delivery mode.
- Owns queue bounds, concurrency policy, errors, health, and cancellation
  semantics at the inference boundary.
- Runs the CPU backend only and honors configured CPU thread settings.
- Keeps the inference path native C++ without Python/NumPy runtime dependencies.
- Measures and documents first-audio latency, real-time factor, throughput,
  and peak memory on identified hardware; performance changes must preserve
  output correctness and turn/cancellation behavior.
- Provides a lightweight observability module for server lifecycle logs and
  per-turn inference measurements.

### `sura` client

- Connects only to an explicitly configured server endpoint; never scans for
  services or guesses ports.
- Sends text and turn lifecycle messages, receives audio, and owns host-side
  playback, saving, forwarding, and integrations.
- May preserve CLI and external-client middleware workflows as separate
  client functions.

## Runtime observability

The container should write useful operational logs to stdout/stderr so Docker's
normal log collection captures them; do not require operators to enter the
container or inspect an application-only log file. Capture the `qwentts.cpp`
log callback and add server-owned events for startup/readiness, turn admission,
first audio, completion, cancellation, errors, and disconnects. Associate turn
events with the explicit turn ID. Record queue wait, time to first audio,
inference duration, generated audio duration, real-time factor, and turn outcome.
Report model/runtime and CPU/thread configuration in a compact startup summary,
plus process memory at startup or on a documented sampling cadence.

Keep normal output readable and low-noise: use concise, consistently formatted
startup and per-turn summary lines; do not emit a line for every audio frame or
routine internal engine step. Include actionable context and stable error codes
for failures. Put verbose native diagnostics behind a configurable debug log
level. Logging must not block inference or network I/O; use bounded buffering
and define behavior when Docker's log pipe is slow or unavailable. The exact
line format and log-level names remain open until implemented.

Do not log input text, reference transcripts, raw audio, or conditioning data by
default. Model/persona identifiers and file paths may reveal local setup, so
keep them configurable or redact them from normal logs. Log format, output
destination, rotation/retention, metric export, and any opt-in content logging
remain open until implemented. The module must not change synthesis output,
turn ordering, or cancellation behavior.

## Private WebSocket protocol direction

Use the versioned, language-neutral WebSocket v1 protocol documented in
[`docs/websocket-protocol.md`](docs/websocket-protocol.md). A single connection
carries JSON control messages and turn-associated binary audio.

The current local executable binds to `127.0.0.1:1129` by default and serves
the protocol at `/v1/tts`. Its complete CLI settings and the wire contract are
listed in [`docs/interface-reference.md`](docs/interface-reference.md) and
[`docs/websocket-protocol.md`](docs/websocket-protocol.md).

```json
{"type":"start","turn_id":"t-123","persona_id":"default","emotion_id":"neutral","seed":41}
{"type":"text","turn_id":"t-123","text":"Hello"}
{"type":"end","turn_id":"t-123"}
{"type":"cancel","turn_id":"t-123"}
```

The **synthesis seed** controls the random choices the model makes while
speaking. To replay a delivery or compare builds, send a fixed integer such
as `41` in `start`. Try another number for a different take. Keep the text,
segment boundaries, model, voice and inference settings the same when
checking repeatability. Different compilers, backends or hardware can still
produce different audio.

Set `SURA_SEED=41` in `.env` and restart the server to use that seed whenever
a client omits `seed`. The default `SURA_SEED=-1` lets the engine choose a
fresh seed per segment. A WebSocket `start.seed` overrides the default for
one turn, including `-1` to request random delivery. Each segment starts
with the selected setting. Check `turn_accepted.seed` for the value in use.

The current protocol defines ready/accepted and terminal events, PCM format,
binary frame metadata, ordering, size limits, duplicate/unknown turn handling,
single-inference concurrency, and error codes. Every audio frame and turn event
is associated with a turn ID. Authentication, TLS, asset catalogs, and
production disconnect/restart acceptance remain open for later phases.
WebSocket `start.delivery_mode` selects `dialogue` (default) or `realtime`;
dialogue segments are bounded to 1 MiB before transmission and conclude with
`segment_ready`, which carries the flushed text and active persona/profile for
subtitle or caption use. The local executable bounds queued audio to 1 MiB per
connection by default;
`--max-audio-queue-bytes` can configure that limit from 64 KiB to 64 MiB for
deployment needs and focused acceptance checks.

### WebSocket and WebRTC relationship

WebSocket v1 remains the server's control and inference API: clients start and
control turns there, and receive dialogue metadata plus framed PCM audio. The
optional `tools/webrtc-gateway.py` prototype connects to that existing API and
adapts its output for browser playback. It sends a generated segment's
`segment_ready` text/profile over a WebRTC data channel and its PCM as paced
WebRTC audio media. Browser offer/answer signaling terminates at the gateway;
the C++ server and `qwentts.cpp` do not implement WebRTC. This keeps the server
protocol reusable for Python, native, and other WebSocket clients while
allowing a separate browser media transport. The gateway is loopback-only by
default and has not met production security/network acceptance criteria; see
the [gateway guide](docs/webrtc-gateway.md).
For message highlighting and WebRTC audio-clock synchronization, see the
[audio synchronization plan](docs/audio-message-sync-plan.md).

The gateway page uses a compact messaging layout: the composer is a single row
with a persona/emotion picker and conversation playback on the left, the text
field in the center, and Send on the right; its content aligns with the top
bar. Each message has its own playback
control that changes from Play to Stop while its audio is active. A click on
Send inserts a message with no following pause; holding Send sets the pause
duration for that message and shows a live duration hint. Status and received captions are available
from small top-bar buttons, and the conversation default pause and file/history
actions are in the hamburger menu. Stop pauses browser playback immediately;
the gateway may take longer to confirm cancellation while native inference
finishes. See the [interface reference](docs/interface-reference.md#optional-development-webrtc-gateway)
and [gateway guide](docs/webrtc-gateway.md) for interaction details.

The WebSocket idle timeout defaults to 300 seconds and can be set with
`--websocket-idle-timeout-seconds`; `0` disables the timeout.

### Cancellation contract to verify

Inspect the pinned engine API and test its behavior before selecting a server
guarantee:

1. **Native cancellation:** signal inference to stop, clear queued input and
   output, then acknowledge.
2. **Output cancellation:** stop accepting input and forwarding audio, let the
   current native call return, discard its result and queued frames, then
   acknowledge. State that CPU work may continue until the call returns.

In both cases, the server must emit no frames for a turn after its successful
cancel acknowledgement. `sura` must independently drop buffered audio for a
cancelled turn. A disconnect or engine failure that prevents confirmation
must be reported as a failure, not a successful cancellation.

## Docker, model, and persona storage

The `sura-server` image contains `/app/models` and `/app/personas` directories
and may bundle a supported default model and the licensed default persona. If
a compatible bundled model exists, load it by default. If no model is
available, ordinary startup should report the missing model and remain
unready; it must not unexpectedly download large weights.

Provide an explicit Hugging Face download command using a pinned repository,
revision, and exact files. Store downloads in `/app/models`, show progress,
validate completed files, and leave partial downloads recoverable. If multiple
compatible talkers are present, require explicit selection or document a
deterministic rule.

Use Docker named volumes mounted at `/app/models` and `/app/personas` for the
default persistent setup. Docker initializes a newly created empty named
volume from files already present at the image mount point; verify this with
the supported Compose configuration. Users may optionally bind host
directories to those paths, but bind mounts are not required. Keep extracted
voice-conditioning data in its own documented persistent cache path or volume.

Define whether user personas extend or replace bundled personas. Require a
neutral WAV per persona, preserve optional transcript support, and document
fallback behavior. Never include personal recordings or downloaded model
weights in source archives or images by accident.

Compose deployment requirements:

- services named `sura` and `sura-server` on a private network;
- `sura` connects to the configured `ws://sura-server:<port>/<path>` endpoint;
- inference port is not published to the host by default;
- named `models` and `personas` volumes, plus cache storage if needed;
- readiness health check becomes healthy only after usable model
  initialization;
- documented, configurable CPU and memory limits;
- container replacement does not lose models/personas or trigger downloads.

Unauthenticated access is acceptable only inside the trusted private Docker
network. Any exposure outside that network requires documented authentication
and transport security.

## Native engine and build requirements

Pin the upstream `qwentts.cpp` base revision and the C ABI version implemented
by this repository's customized engine. Build its CPU backend in a reproducible
multi-stage Docker build or consume a verified native artifact. Record
compiler/build options, runtime libraries, supported CPU baseline,
architectures, model compatibility, and licenses.

The customized engine is the baseline, not the original serialized upstream
implementation. In the repository history, commit `094921c` replaced the
streaming codec's inline decode path with a bounded `CodecExecutor`: it owns
queued codec work, can decode on a worker while talker generation advances,
and applies backpressure when queued codec frames reach capacity. Setting
`QWEN_CODEC_SYNC=1` makes posted codec work wait at a barrier for the
synchronous comparison path. The overlap is used for callback streaming; the
buffered batch-output path decodes after generation. Preserve this behavior and
all other existing local engine changes during service integration.

The current ABI already exposes talker worker count through
`qt_init_params.cpu_threads` (ABI v6), streaming codec frame cap through
`qt_init_params.cpu_stream_frames` (ABI v7), and the independent codec backend
worker count through `qt_init_params.cpu_codec_threads` (ABI v8). Zero thread
settings automatically split the process-visible physical CPU budget across
talker and codec workers; positive values explicitly override the split. Older
callers retain automatic thread selection and the legacy eight-frame streaming
cap. The service should use this public API wherever practical. Further engine
changes are permitted when they address a demonstrated functionality,
performance, concurrency, or architectural need; record the reason and
behavioral impact, then run relevant regression tests and compare performance
benchmarks against the customized baseline.

The public API must be inspected for model initialization/teardown, reference
conditioning, frame callback lifetimes, thread safety, error recovery, and
cancellation. Verify output and persona behavior with the exact model pair
Sura currently uses. The wrapper/server language itself does not change model
performance materially; the native engine performs inference.

The vendored engine contains a bounded codec executor that copies predicted
code batches into owned commands and can run codec decode while the talker
advances. Callback delivery runs on the codec executor thread and lane
retirement waits for queued work to drain. Real-model checks cover overlap,
queue backpressure, cancellation, multi-lane retirement, and performance; the
remaining failure-injection, CPU-topology, and concurrent-throughput work is
tracked in the progress report. The design and acceptance plan are in
[`docs/streaming-parallelism-design.md`](docs/streaming-parallelism-design.md).

### Optional CPU BLAS backend

The vendored ggml BLAS backend is enabled in the default build. Install a BLAS
development library (OpenBLAS is supported) before configuring; use
`-DSURA_ENABLE_BLAS=OFF` only to build without it. The scheduler sends
BLAS-supported operations to BLAS and runs unsupported operations on CPU.
BLAS is a CPU backend, not a GPU backend.

The development `qwen-tts` CLI chooses a default backend based on output mode.
Codec/talker overlap applies to callback streaming (`-o -`); buffered batch
output decodes after generation and does not use stage overlap.

- Buffered WAV output (the default, or `-o output.wav`) selects BLAS when it is
  built, otherwise CPU. This mode favors sound quality and does not stream
  frames while generating.
- Callback streaming (`-o -`) selects the CPU backend by default to favor
  lower first-audio latency and faster generation on the measured host.
- `--backend cpu`, `--backend blas`, or `--backend mkl` explicitly selects a
  backend in either mode. `mkl` validates that this binary's compiled BLAS
  vendor is Intel oneMKL, then selects the same ggml `BLAS` device. Either BLAS
  vendor can be used with codec overlap in streaming mode. oneMKL SGEMM is
  limited to one thread per call because multithreaded MKL produced distorted
  audio in model-backed checks; configured CPU fallback workers are unchanged.
- An existing `GGML_BACKEND` environment setting overrides the mode default
  unless `--backend` is supplied. An explicit BLAS choice fails during
  initialization if BLAS was not built; `--backend mkl` also fails unless the
  compiled BLAS vendor is Intel oneMKL.

Select the backend on each `qwen-tts` command. The model, codec, and reference
voice arguments are shared by all three choices:

```sh
# CPU backend
printf '%s\n' 'Hello there.' | qwen-tts --backend cpu \
  --model /path/to/talker.gguf --codec /path/to/codec.gguf \
  --ref-wav /path/to/neutral.wav -o hello-cpu.wav

# Generic BLAS backend (uses the vendor linked into this build, such as OpenBLAS)
printf '%s\n' 'Hello there.' | qwen-tts --backend blas \
  --model /path/to/talker.gguf --codec /path/to/codec.gguf \
  --ref-wav /path/to/neutral.wav -o hello-blas.wav

# Intel oneMKL vendor; run this binary after activating oneAPI
. /opt/intel/oneapi/setvars.sh
printf '%s\n' 'Hello there.' | qwen-tts --backend mkl \
  --model /path/to/talker.gguf --codec /path/to/codec.gguf \
  --ref-wav /path/to/neutral.wav -o hello-mkl.wav
```

These examples write buffered WAV files. For callback streaming, use `-o -`
and redirect stdout to a WAV file; the same `--backend` choices apply. CPU is
the default for callback streaming, while BLAS is the default for buffered
output when available. OpenBLAS, oneMKL, and BLIS are build-time vendors for
the generic `blas` device. The CLI's `mkl` and `blis` selectors are
vendor-checked aliases that reject builds linked to another vendor. BLIS
installation, build commands, verification, and current limits are in the
[BLIS guide](docs/blis-backend-plan.md). `QWEN_CODEC_SYNC=1` runs the
serialized codec baseline for
benchmark comparison; it changes the execution path, not the backend. The
[backend benchmark report](docs/backend-benchmarks.md) compares the saved
long-text outputs and measured results. Build commands and oneMKL activation
details are in the [oneMKL guide](docs/onemkl-backend-plan.md).

On the current host, the longer listening sample measured RTF 1.182 with CPU
overlap and 1.961 with BLAS overlap. The user judged the BLAS sample's speech
naturalness and beauty to be amazingly better. Treat that as subjective
listening feedback, separate from the measured performance: CPU overlap is
the recommended default for live streaming, while BLAS is the recommended
default for buffered batch output when quality is the priority. The exact
inputs, CPU use, and WAV paths are recorded in
[`docs/streaming-parallelism-progress.md`](docs/streaming-parallelism-progress.md)
and the [backend benchmark report](docs/backend-benchmarks.md).

The server process accepts `SURA_BACKEND=cpu` or `SURA_BACKEND=blas` for its
single initialized runtime. It does not choose a different backend by output
mode. The mode-based selection described above applies to the standalone
development CLI only. `SURA_EXECUTION_MODE=overlap|serialized` independently
selects CPU overlap or serialized codec execution. The WebRTC server settings
window exposes both selectors, alongside supported startup settings. An
authenticated `PUT /v1/settings` updates `.env` and safely restarts the server
after active inference and cache maintenance finish. The backend selector
offers CPU and BLAS when BLAS is present in the build; the BLAS vendor itself
(such as OpenBLAS, oneMKL, or BLIS) is selected at build time.

For local development, `./build/sura-server` uses documented local asset
fallbacks and default listener settings. To save host-specific paths and
performance settings, copy [`.env.example`](.env.example) to `.env`; the server
loads it automatically from the working directory. Explicit CLI options take
precedence over OS environment variables, which take precedence over `.env`.
See the [interface reference](docs/interface-reference.md#runtime-environment-and-env)
for supported `SURA_*` keys and `--env-file` usage.

Install the development package for the BLAS library first. For OpenBLAS, use a
separate build directory and select the OpenBLAS vendor explicitly:

```sh
cmake -S third_party/qwentts.cpp -B /tmp/qwen-openblas \
  -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=ON \
  -DGGML_BLAS_VENDOR=OpenBLAS
cmake --build /tmp/qwen-openblas --target qwen-tts --parallel 6
```

Build the CLI with BLAS enabled as shown above. The default CLI policy selects
BLAS for buffered output and CPU for `-o -` streaming. To override this, pass
`--backend cpu` or `--backend blas`. For older command lines, `GGML_BACKEND`
remains an environment override when `--backend` is omitted. On Linux, add the
build directory to `LD_LIBRARY_PATH` if the dynamic linker cannot find its
ggml libraries:

```sh
export LD_LIBRARY_PATH="/tmp/qwen-openblas${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
# Batch: BLAS is selected by default; force the CPU backend with --backend cpu.
printf '%s\n' 'Hello there.' | /tmp/qwen-openblas/qwen-tts \
  --model /path/to/talker.gguf --codec /path/to/codec.gguf \
  --ref-wav /path/to/neutral.wav -o batch.wav

# Streaming: CPU overlap is selected by default; force BLAS with --backend blas.
printf '%s\n' 'Hello there.' | /tmp/qwen-openblas/qwen-tts \
  --model /path/to/talker.gguf --codec /path/to/codec.gguf \
  --ref-wav /path/to/neutral.wav -o - > stream.wav
```

Use `--backend blas` for the first command to compare buffered CPU and BLAS
outputs, or `--backend cpu` for the second command to compare streaming
backends. The startup and backend load logs identify the effective choice.
BLAS remains limited to operations it supports; the scheduler runs other
operations on CPU.

Intel oneMKL is selected as the **build-time vendor** for ggml's generic BLAS
backend. The runtime device is still named `BLAS`; `--backend mkl` is a
vendor-checked alias that rejects binaries linked against another BLAS
implementation. oneMKL SGEMM calls use a thread-local one-thread limit to keep
overlapping talker/codec work from changing a process-wide MKL thread setting;
this also avoids the distorted output seen with multi-threaded MKL calls. With
that fix, the same-seed long sample completed at 29.12 seconds, RTF 1.243, and
1.63-second first audio. The resulting WAV is available at
`/tmp/sura-longtext-onemkl-fixed.wav`. For the Intel development package,
environment activation, build command, and acceptance checklist, see
[`docs/onemkl-backend-plan.md`](docs/onemkl-backend-plan.md). For measured
OpenBLAS results and comparison commands, see
[`docs/performance-review.md`](docs/performance-review.md).

## Implementation phases

1. **Pin and inspect:** record engine commit and ABI; inspect the public header
   and implementation for every API item above.
2. **Native smoke:** create a minimal C++ harness that loads the supported
   CPU GGUF pair, conditions one configured persona, and produces valid audio.
3. **Streaming/cancellation spike:** verify callback frame format, first-frame
   behavior, threading, and the strongest cancellation guarantee actually
   supported.
4. **Protocol core — state component implemented:** bounded turn state,
   validation, readiness, ID reuse rules, shared inference admission, and the
   cancellation-fence transition exist without Docker/network dependencies.
   Runtime fault-injection and broader protocol acceptance remain open.
5. **WebSocket service — initial local implementation complete:** JSON controls,
   binary audio framing, readiness, bounded queues, one-turn admission,
   cancellation output fencing, and basic process lifecycle are implemented.
   Focused local checks verified model-backed audio, input backpressure,
   cancellation after audio begins, two-client busy admission, disconnect
   recovery, clean process restart, and output-queue saturation at both the
   65,536-byte configured limit and the 1 MiB default. Broader concurrency,
   production disconnect/restart, and observability acceptance remain open.
6. **Asset operations, HTTP discovery, and live debugging — local model discovery, persona catalog, profiles,
   transcripts, and conditioning cache implemented; model-backed acceptance
   remains open:** startup reuses local models and never downloads. The root
   `catalog.json` validates profile IDs; each persona can provide transcript
   strings in `reference_texts.json` or matching `.txt` files. Missing known
   profiles fall back to the default neutral voice. Extracted conditioning is cached
   under `/app/cache/conditioning`. `GET /` provides API discovery;
   `/v1/info`, `/v1/models`, `/v1/catalog`, `/v1/cache/refresh`,
   `/v1/cache/status`, `/v1/debug`, `/health/live`, and `/health/ready` expose
   server details, asset refresh, and opt-in turn diagnostics. See
   [`docs/websocket-protocol.md`](docs/websocket-protocol.md).
   Run `tools/download-default-model.sh --models-dir DIR` only to install a
   missing pinned model pair; existing files are verified and reused offline.
   See
   [`docs/asset-operations.md`](docs/asset-operations.md) for supported setup.
7. **Docker deployment:** add CPU-only image and Compose services with private
   networking, named volumes, health checks, and resource limits.
8. **Sura client:** connect through explicit configuration; map turn/audio
   events to host playback, WAV output, and forwarding.
9. **End-to-end acceptance:** verify startup, readiness, streamed text/audio,
   WAV writing, cancellation, busy/backpressure, invalid messages, disconnects,
   restarts, persistence, and resource limits.

Develop and verify `sura-server` as an independent project. The existing
single-process runtime is a behavioral comparison baseline, not a build-time or
runtime dependency of this project.

## Acceptance criteria

- `sura-server` links to this repository's pinned, customized `qwentts.cpp`
  baseline and preserves its existing CPU overlap mechanisms and other engine
  optimizations.
- Future engine changes have a documented justification and pass relevant
  regression tests and performance benchmarks against the customized baseline.
- The supported CPU talker/codec GGUF pair and configured personas load and
  produce valid audio with documented fallback behavior.
- Model loading happens once, readiness reflects usable inference, and
  competing turns receive explicit busy behavior.
- Incremental text produces streamed audio in the documented format.
- Start/text/end/cancel turn behavior, bounded queues, and no-late-audio after
  successful cancel acknowledgement are tested.
- Cancellation documentation matches the native engine's verified capability.
- Docker works with bundled assets or persistent named volumes; downloads are
  explicit and persist across container replacement.
- `sura` connects to the explicit private endpoint and can play, save, or
  forward the received audio on the host.
- CPU-only operation, resource limits, health/readiness, supported platforms,
  engine revision/ABI, model requirements, licenses, and known limitations are
  documented and reproducible.
- The native runtime has no Python/NumPy dependency, and its latency,
  real-time factor, throughput, and peak memory are measured and documented
  with hardware and settings so optimization claims can be reproduced.
- CPU inference uses only available physical cores, excludes SMT siblings,
  respects Docker CPU allocation/cpuset constraints, and reports the selected
  cores and effective thread count.
- Server lifecycle and per-turn events expose timings, outcomes, and native
  diagnostics without logging input text, transcripts, or audio by default;
  observability remains non-blocking and does not alter synthesis behavior.

## Verification matrix

Use the same model pair, persona WAVs/transcripts, and text input for baseline
and `sura-server` runs. Record hardware, CPU limits, engine revision, and
settings.
Verify at least:

- startup, readiness, shutdown, missing/corrupt model diagnostics;
- sample rate, channels, encoding, generated duration, playable WAV;
- first-frame latency and continuity while text streams;
- persona selection, transcript use, cache hit/miss, neutral fallback;
- end and cancellation during queued text and active native inference;
- no frames after stop ack and successful subsequent turn;
- busy response, bounded buffering, and input backpressure;
- client disconnect, service restart, and named-volume persistence;
- explicit model download and restart without re-downloading;
- host playback, save, and forwarding from `sura`.

## External engine references

- [`qwentts.cpp` project and public API](https://github.com/KoljaB/qwentts.cpp)
- [`realtimetts-qwen-native` Python binding and wheel packaging](https://github.com/KoljaB/realtimetts-qwen-native)

Rust experimentation is paused while C++ feature development continues.
The tested Rust service is preserved on `experiment/rust-server` at
`e27dc30`. See the [experiment checkpoint](docs/rust-server-experiment.md)
and [two future Rust engine scopes](docs/rust-engine-scopes.md).
Both engine rewrite scopes remain unimplemented proposals.

Benchmark summaries and recording inventories are organized in the
[benchmark catalog](benchmarks/README.md). Each local bundle keeps its report,
data and generated audio together. Source links target tracked summaries.
Full archives can be exported locally, but no downloads have been published.
The [benchmark overview](docs/backend-benchmarks.md) remains authoritative
for recorded measurements.

The [Linux launcher](docs/linux-launcher.md) checks `~/models` and
`~/personas` by default, asks only for missing required paths, and saves
per-user setup. `SURA_MODELS_DIR`, `SURA_PERSONAS_DIR` and `SURA_SEED`
or launcher flags override the saved values. Download the Linux x86_64
archive or Debian package from the
[current release](https://github.com/soroush-zendedel/sura-server/releases/tag/v0.1.2).
Run `sura-server --uninstall` to remove the app, setup and cache. Models and
personas stay unless `--remove-models` or `--remove-personas` is specified.

For a native source-build user installation, run `./tools/install-linux.sh`.
It installs the `sura-server` command under `~/.local/bin` and supplies the
default persona offline under `~/personas`. Missing TTS weights can be
downloaded explicitly with `sura-server --download-models` or through the
startup offer. `--clear-cache`, `--reset-config` and `--fresh-start` manage
local state while preserving model weights and recordings.
See the [Linux installation and setup guide](docs/linux-launcher.md).

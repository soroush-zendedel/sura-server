# Rust server experiment

**Status — paused for future work.** See the [two engine rewrite scopes](rust-engine-scopes.md).

**Checkpoint — milestones 1–3 implemented, initial comparison complete on `experiment/rust-server`.** The C++
baseline with configurable seeds is `4133d4c`. The native adapter is implemented
under `sura-server-rust/`. The initial WebSocket slice passed live checks.
Turn control, concurrency admission and cancellation passed focused checks.
The seed-42 long-text comparison passed with identical PCM across all 18 turns. The [project README](../README.md)
defines requirements and acceptance. The [WebSocket reference](websocket-protocol.md)
defines message ordering and framing. This plan covers a limited experiment.

## Question and decision

Can a small Rust service deliver the same Qwen speech through the existing
WebSocket protocol with comparable latency, throughput and memory use?
Can we keep unsafe code confined to one auditable native interface?

The maintainer preferred the Clang recordings in the [compiler comparison](backend-benchmarks.md#gcc-and-clang-overlap-smoke-comparison-2026-12-21).
Use Clang for the shared native code. Rust will own the connection, turn
state, queues, cancellation and PCM framing. The existing engine will still
perform sampling and audio decoding. A change in the sound of one clip
requires investigation before attributing it to the server language.

Stop after a working vertical slice and a comparison report. Expand only
after reviewing audio differences, performance, implementation complexity
and the cost of maintaining two services. A Rust implementation of ggml,
model loading, tensor kernels or the Qwen codec would be a separate project.

## Proposed layout and build

Keep the prototype inside this repository under `sura-server-rust/`.
The directory and modules below are proposed. Existing native builds should
continue to work with only the C++ prerequisites.

| Proposed file | Responsibility |
| --- | --- |
| `Cargo.toml`, `Cargo.lock` | Rust edition, tested toolchain requirement and pinned dependencies |
| `src/lib.rs` | Startup, configuration and orderly shutdown |
| `src/native.rs` | Private C bindings, context ownership and callback lifetimes |
| `src/worker.rs` | Exclusive engine access, bounded work and cancellation |
| `src/protocol.rs` | JSON controls, turn states, limits and binary framing |
| `src/session.rs` | WebSocket handshake, read loop and single ordered writer |
| `tests/` | Deterministic fake engine and loopback tests |

1. Record Rust and Cargo versions before starting. Neither executable was on
   PATH during planning. Select a stable toolchain and commit the lockfile.
   Evaluate Tokio, tokio-tungstenite and serde for transport and JSON.
   Keep the runtime independent of the parent Python application.
2. Build the [Clang Release baseline](build-and-packaging.md#choose-gcc-or-clang)
   and run its six model-free tests. Use CPU overlap and disable OpenMP and
   BLAS for this comparison. These commands exercise the C++ baseline only.

   ```sh
   cmake --preset release-clang -DGGML_OPENMP=OFF -DSURA_ENABLE_BLAS=OFF
   cmake --build --preset release-clang
   ctest --preset release-clang
   ```

3. Reuse the exact `qwen-core` static archive and ggml libraries linked by
   [the C++ target](../CMakeLists.txt). First try an opt-in CMake executable
   with a minimal C++ entry point that calls the Rust static library. Have
   Cargo produce the library in the build tree. Link it through CMake with
   `qwen-core` and the Rust toolchain's required system libraries. Verify
   dependency rebuilds, link order and runtime library resolution. The
   optional `QWEN_SHARED` target compiles a separate copy of the engine.
4. Record the archive and ggml file hashes for both executables. Verify
   loaded library paths. Fail the comparison if the two builds differ in
   native inputs. Keep the vendored sources unchanged.

## Implemented native synthesis command

The opt-in `sura-rust-native` executable runs Rust configuration, reference
WAV parsing, context ownership, synthesis callbacks, PCM conversion and WAV
output. A small `native.cpp` bridge uses the pinned C API defaults and
structures, avoiding duplicated versioned structure layouts in Rust.
This replaces the proposed direct structure bindings for milestone 1.
The bridge links the same `qwen-core` target as C++. The WebSocket layer uses pinned tungstenite, serde_json and url dependencies.
Cargo.lock pins the complete dependency graph.

With Rust and Cargo 1.75 or later on PATH, fetch the locked dependencies
once, then configure and build

```sh
cargo fetch --manifest-path sura-server-rust/Cargo.toml --locked
cmake --preset release-clang -DGGML_OPENMP=OFF -DSURA_ENABLE_BLAS=OFF \
  -DSURA_BUILD_RUST_EXPERIMENT=ON
cmake --build --preset release-clang
cargo test --manifest-path sura-server-rust/Cargo.toml --locked --offline
cargo fmt --manifest-path sura-server-rust/Cargo.toml -- --check
ctest --preset release-clang
```

Generate speech using explicit local assets and an unused output filename

```sh
taskset -c "$PHYSICAL_CPUS" build/release-clang/sura-rust-native \
  "$TALKER" "$CODEC" personas/default/neutral.wav \
  outputs/rust-native.wav "Hello there." 41 3 3
```

Select `PHYSICAL_CPUS` from process-visible physical cores. The final two
arguments explicitly set talker and codec thread counts. The command forces
CPU overlap and stream width four. It does not read `.env`.
It refuses to overwrite output files. An error after creation can leave a
partial WAV for diagnosis. The adapter is confined to its owning thread.
Callbacks encode borrowed samples before returning, reject nonfinite audio
and catch Rust panics. The file command writes synchronously. The server
uses the bounded worker queue documented below. This command is a development check, with no network listener.

## Milestone 1 — native adapter

Read the pinned [C API](../third_party/qwentts.cpp/src/qwen.h) alongside
[NativeRuntime](../src/runtime.cpp). Generate or verify bindings against
that header with `QWEN_STATIC`. Check sizes, alignment and field offsets of
the parameter, voice and output structures against a small C probe. Run the
existing `test-abi-c` executable as an additional C API check.

- One dedicated worker creates, uses and frees the opaque context. Initialize
  native defaults with `qt_init_default_params`, set explicit local model
  paths and thread counts, then call `qt_init`. Load the licensed
  [neutral profile](../personas/default/LICENSE.md) as mono 24 kHz PCM16.
  Match [WAV normalization](../src/audio/wav.cpp) and call
  `qt_extract_voice_ref` once. Begin with speaker-only conditioning.
- Use `qt_tts_default_params` and `qt_synthesize`. Retain C strings, voice
  buffers and callback state until the blocking call returns. Encode borrowed
  float samples before the callback returns. Keep the callback nonblocking,
  prevent panics from crossing the C boundary and distinguish a full queue
  from cancellation. Copy `qt_last_error` immediately on the calling thread.
- Use ownership guards for `qt_audio_free`, `qt_voice_ref_free` and
  `qt_free`. Join the worker before teardown. Exercise initialization
  failure, callback failure and repeated turn cleanup.

**Exit check.** Produce one complete utterance directly from Rust and verify
its sample rate, nonempty finite samples and native completion status. Test
PCM clipping and byte order against [the C++ fixture](../tests/test-framing.cpp).

## Milestone 2 — one WebSocket turn

Bind to an explicit loopback endpoint. Implement the existing `/v1/tts`
upgrade with subprotocol `sura.tts.v1`. Accept the bundled default neutral
voice and explicit realtime delivery for the first test. Advertise readiness
only after successful initialization. Missing assets must yield a bounded
error without a download. Reject unsupported modes and profiles explicitly.
Keep the prototype private until it implements the complete contract.

After the server sends `ready`, send the first message and wait for
`turn_accepted` before sending the remaining controls.

```jsonl
{"type":"start","turn_id":"rust-001","delivery_mode":"realtime"}
{"type":"text","turn_id":"rust-001","text":"This is a focused server acceptance check."}
{"type":"end","turn_id":"rust-001"}
```

Flush pending text at end. Verify every binary message against
[the frame encoder](../src/protocol/audio_framing.cpp). Check the SURA magic,
version, big-endian ID length and sequence, matching UTF-8 ID and nonempty
little-endian signed PCM16. Sequence starts at zero. Wait for the final
frame before emitting exactly one `turn_complete`. Reuse the connection for
a second turn with a fresh ID. Keep playback and saving in the client.

## Milestone 3 — failure and concurrency checks

- Match [core limits](../include/sura-server/protocol_core.hpp) and the
  [session queues](../src/server/session.hpp). Bound text and outgoing audio
  by bytes, including posted and in-flight frames. Start with the existing
  1 MiB audio limit. Admit one turn per context. Verify a busy client can
  retry the same ID after release.
- Use a fake worker to force malformed controls, duplicate IDs, input
  overflow, a blocked write, output pressure and disconnects. Check that
  reservations are released on every exit path.
- Cancel before and after first audio. Wake the worker, signal the native
  cancellation callback, discard queued audio and wait for worker completion
  and any outstanding write before acknowledging. Reject late frames and
  confirm admission recovers. Measure cancellation delay on real weights.
- Shut down during active inference, join all work and verify clean exit.
  Run Rust formatting, Clippy and tests plus the existing C++ suite.
  Record unsupported protocol cases separately. Dialogue, multiple voices,
  admin routes, refresh, WebRTC and packaging are beyond this first slice.

## Milestone 4 — controlled comparison

Use two distinct checks to separate adapter correctness from live behavior.

**Fixed-seed audio check.** Send `"seed":41` in the C++ WebSocket
`start` and verify `turn_accepted.seed`. Pass the same seed to the proposed
Rust adapter. Use identical input samples, text, conditioning,
chunk width and engine defaults. Repeat within each language first. Compare
sample counts, frame sequences and decoded PCM hashes across languages.
On mismatch, locate the first divergent sample and compare pre-encoding
float output, clipping and callback boundaries. Save paired WAVs with
anonymous labels for listening. Record observed repeatability and explain
divergences before making a quality claim.

**Live server check.** On the same idle host, use one logical CPU per
available physical core. On the original six-core machine use CPUs 0–5
after rechecking affinity, three talker and three codec workers, stream
width four, CPU overlap, the local 0.6B Base Q4_K_M model pair and bundled
neutral voice. Match queue sizes and warmup policy. Run one server at a
time. Alternate which server goes first across three paired rounds. Use
the same [realtime probe](../tools/README.md#realtime-regression-probe) once
per server per round, for nine turns each.

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port "$PORT" \
  --only-realtime --pid "$SERVER_PID"
```

Use the selected listener port and its local process ID. Check that the
client receives the same event types and valid framing for both services.
Report first audio, total wall time, emitted seconds, wall time divided by
audio duration (RTF), active turns per minute and peak RSS. Record startup
and conditioning separately. Keep raw logs, JSON and audio in fresh ignored
output directories. Report individual results, medians and ranges with
hardware, revisions, toolchain versions and settings. Add measured results
to [the benchmark report](backend-benchmarks.md) and any new driver commands
to [the tools guide](../tools/README.md).

## Review gate

Require a passing turn, bounded memory under pressure, cancellation fencing,
admission recovery and clean shutdown before considering broader parity.
Investigate repeatable audio differences and performance changes beyond
run-to-run variation. Numeric performance thresholds remain open. Conclude
with a decision to expand, revise or retire the experiment and the evidence
for that decision.

## Milestone 1 verification record

The adapter was built with Rust/Cargo 1.75.0 and Clang 20 on Linux.
The toolchain was extracted into the ignored build directory because Rust
was absent and the rustup HTTPS endpoint was unreachable. Native builds
used CPU overlap with OpenMP and BLAS disabled. Both executables link the
same CMake qwen-core target and resolve ggml from the same build directory.

- Offline locked Cargo tests passed three checks for PCM fixture bytes,
  nonfinite sample rejection and callback write failure.
- The six Clang C++ checks passed.
- A live local-model check with the bundled licensed neutral voice, seed 41,
  stream width four, three talker and three codec threads produced 19,200
  samples at 24 kHz. CPU affinity selected CPUs 0–5 on the development host.
- Repeating the seeded command produced a byte-identical WAV. Missing
  model initialization returned an error without creating an output file.
  Rust formatting and local documentation link checks passed. Clippy was
  unavailable in the extracted toolchain.
- This is adapter correctness evidence. Cross-language audio comparison,
  performance comparisons remain open. No Rust performance or quality advantage has been established.


## Implemented WebSocket slice

Start the optional executable with explicit local assets and positive thread
counts. The address must be loopback. Variables below select local model
files and the process-visible physical CPU set.

```sh
SURA_SEED=41 taskset -c "$PHYSICAL_CPUS" build/release-clang/sura-rust-native \
  serve 127.0.0.1:1129 "$TALKER" "$CODEC" personas/default/neutral.wav 3 3
python3 tools/rust-websocket-smoke.py --port 1129 \
  --output-dir outputs/rust-websocket-check
```

The smoke output directory must be new. It receives three WAVs and a JSON
report of sample counts, frame counts and PCM hashes.

The service requires `/v1/tts` and subprotocol `sura.tts.v1`.
It sends `ready` after loading assets, or `not_ready` when loading fails.
It never downloads models. Each start requires `delivery_mode: "realtime"`.
Only omitted or explicit `default` persona and `neutral` profile are
accepted. The process environment `SURA_SEED` defaults to -1. This prototype
does not load `.env`. A start seed overrides it for that turn.

Supported controls are `start`, `text`, `end` and `cancel`. The start acknowledgement
echoes the seed and delivery mode. Text pieces concatenate verbatim, up to
16 KiB per text control and 48 KiB per turn. Synthesis begins at end.
Each native PCM callback is sent through ordered SURA binary frames before
`turn_complete`. Empty text completes without audio. IDs must contain
1–128 UTF-8 bytes and cannot repeat on a connection. After 1,024 accepted
turns the client must reconnect. WebSocket message/frame limits are 64 KiB.

One dedicated worker creates, conditions, uses and destroys the native context.
Up to 32 connection threads handle reads and ordered writes independently.
A global reservation admits one turn at a time, including turns awaiting
text or end. Competing clients receive `busy` and can retry the same ID
after release. The worker keeps the reservation after disconnect until native
inference has stopped.

Text remains bounded to 48 KiB per turn. The work queue holds one job.
The audio queue defaults to a 1 MiB budget. Set
`SURA_RUST_AUDIO_QUEUE_BYTES` to an integer from 65536 through 1048576 in the
process environment before startup to change it. Queue capacity budgets each
4096-byte PCM block plus the largest allowed SURA header. There can additionally
be one block in the native callback and one frame being written, along with
tungstenite's 64 KiB write buffer and operating-system socket buffers.
A full audio queue immediately stops production and reports
`output_backpressure` after the worker finishes. It does not block the native
callback waiting for a slow client.

A cancel before end immediately discards pending text. During inference it
sets the native cancellation callback, discards uncommitted audio and waits
for worker completion. Audio already handed to the socket precedes the
`cancelled` event. No audio from that turn is sent after the acknowledgement.
A client whose socket cannot flush receives no cancellation acknowledgement
until flushing succeeds. A write stalled for five seconds closes the session.
Idle reads expire after 300 seconds. Disconnects signal cancellation and free
admission once native inference returns.

The pinned engine checks cancellation during generation, but a long native
prefill can delay it. The live check below observed a delay of about 2.8 seconds.
Do not assume immediate interruption of model computation.

SIGINT and SIGTERM stop admission, cancel active session work, join connection
threads and then join the native worker before releasing the model. Incomplete
handshakes have a five-second timeout. Shutdown can also wait for native
prefill to return.

Profile, silence, dialogue, HTTP discovery/admin and WebRTC remain unsupported.
Text is still concatenated and synthesized only after end. Streaming text
segmentation and full feature parity are separate work.

### Milestone 2 verification record

Rust/Cargo 1.75.0 and Clang 20 built the server on the same host as milestone
1 with CPU overlap, OpenMP/BLAS disabled, stream width four and three talker
plus three codec threads.

- Four Rust unit tests passed, including malformed start/seed validation.
- The model-free Rust loopback test checked the upgrade path, required
  subprotocol, `not_ready` event and start rejection with missing assets.
- The live smoke passed three turns on one connection with bundled neutral
  conditioning and the local 0.6B Base Q4_K_M model pair. Each turn emitted
  19,200 samples in ten correctly sequenced audio frames. Explicit and
  inherited seed 41 yielded identical PCM. Seed 42 yielded different PCM.
  Split text input and terminal ordering passed. Unsupported modes/profiles,
  malformed seeds and duplicate IDs were rejected.
- Local listening artifacts are in `outputs/rust-websocket-phase2/`.
  This is a functional check, with no cross-language quality or performance
  conclusion.


## Milestone 3 verification record

The Clang CPU overlap build with bundled neutral conditioning and seed 42
passed the following focused checks. These are local reproducible checks,
not user-reported listening results.

```sh
cargo test --manifest-path sura-server-rust/Cargo.toml --locked --offline
ctest --preset release-clang --output-on-failure
python3 tools/rust-control-check.py --port 1129
```

The control check requires a ready Rust server on the selected port and generates
short speech plus cancellation stress turns. It checks the 48 KiB input bound,
busy admission across two clients, retry with the previously rejected ID,
cancel before end, cancel during prefill and after first audio, no old-turn
frames after acknowledgement, successful subsequent speech, and disconnect
recovery.

The live run measured cancellation acknowledgement delays of 0.0004 seconds
before end, 2.7703 seconds during long prefill and 0.0054 seconds after first
audio. These timings describe one run, not latency guarantees. SIGTERM during
another long prefill returned exit status zero after 1.9182 seconds and logged
`rust websocket shutdown complete`.

Eight Rust tests passed. A deterministic fake-worker loopback check injects
late audio after cancellation and forces output pressure, then verifies
terminal ordering and admission release. Unit checks also fill the bounded
callback queue and verify nonblocking cancellation and reservation ownership
after a session drops. Seven CTest checks passed, including missing-model
Rust loopback. A fake-producer test also saturated a real loopback socket
while the client stopped reading. The session timed out, cancelled the worker
and released admission. The Rust suite completed in 5.78 seconds. Sanitizer
coverage of the Rust boundary and controlled performance comparisons remain open.


## Initial controlled comparison result

The [seed-42 long-text report](backend-benchmarks.md#rust-and-c-websocket-long-text-comparison-seed-42)
records three alternating paired rounds, with nine measured turns per service
using the full earlier garden passage. Both servers produced identical PCM
in every turn. Median first audio was 0.789 seconds for C++ and 0.840 seconds
for Rust. Median end-to-end RTF was 1.280 and 1.293 respectively. Rust median
turn time was about 1.0% higher, with overlapping ranges and about 3.1 MiB less
peak RSS. The services used the same Clang native archive and ggml libraries.

This fulfills the initial experiment's functional and comparison scope.
The result supports keeping the stable C++ baseline while evaluating further
Rust work for maintenance or feature benefits. It does not establish a Rust
performance or quality improvement. Full protocol parity, Rust sanitizer
coverage and broader hardware validation remain open.

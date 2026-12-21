# Rust server experiment

**Status — paused for future work.** The implemented Rust service, turn-control
checks and seed-42 comparison are preserved on `experiment/rust-server`
at checkpoint `e27dc30`. Active feature development continues on
`maintenance/developer-experience`, with C++ runtime baseline `4133d4c`.

The Rust experiment used the shared Clang-built Qwen engine. All 18 long-text
turns produced identical PCM. Median turn time was 33.48 seconds for C++ and
33.83 seconds for Rust on the recorded host. The detailed implementation,
driver and results are on the experiment branch. No Rust runtime is integrated
into this C++ checkout.

See [future Rust engine scopes](rust-engine-scopes.md) for a Rust Qwen
implementation using ggml and a fully Rust CPU inference stack. Both are
unimplemented proposals. The original plan below remains historical context.
The [project README](../README.md) defines current requirements.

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

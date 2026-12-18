# `qwentts.cpp` capability report

This report summarizes the public API and relevant implementation in the
vendored `qwentts.cpp` snapshot. It is an engineering reference for wrapping
the engine in `sura-server`; the project [`README.md`](../README.md) remains the
authority for product requirements and acceptance criteria.

**Inspected source:** `third_party/qwentts.cpp/src/qwen.h`, `qwen.cpp`,
`backend.h`, the `qwen-tts` CLI, and the paired `ggml` source. The vendored
engine revision is recorded in the root README. API details must be rechecked
if that snapshot changes.

## What the engine is

`qwentts.cpp` is the native C++17 inference engine. Its public C ABI wraps the
talker model, code predictor, tokenizer, codec, and backend in one opaque
`qt_context`. The caller initializes that context once, uses it for one or more
synthesis calls, and releases it with `qt_free`.

The engine performs model inference and can emit or return audio. It does not
provide the `sura-server` application: it has no WebSocket listener, Sura
configuration loader, persona catalog/discovery policy, network protocol,
Docker service, or host playback/saving integration.

## Initialization and lifetime

Public functions:

- `qt_init_default_params` initializes the ABI-versioned startup struct.
- `qt_init` loads the talker GGUF, codec GGUF, tokenizer metadata, and backend;
  it returns `NULL` on failure and records a diagnostic in `qt_last_error`.
- `qt_free` releases the context and joins its internal worker if batch mode
  was enabled.
- `qt_version` reports the engine build identity.
- `qt_log_set` installs a process-global logging callback.

Both model paths are required. The model architecture and synthesis mode are
read from GGUF metadata; callers do not choose Base, CustomVoice, or VoiceDesign
with an init flag. The server must validate compatible files and keep the
context resident instead of reloading it for each turn.

Initialization settings in `qt_init_params`:

| Setting | Meaning | CPU server notes |
|---|---|---|
| `talker_path`, `codec_path` | Required GGUF paths | Natural server startup configuration. |
| `max_batch` | `0` or `1` selects single-sequence mode; values above one start an internal batching worker | Batch mode queues calls internally without a documented queue bound. Server admission must be bounded before calling it. Start with `1` unless batching is separately justified and measured. |
| `codec_chunk_sec` | Chunk size for buffered codec decode; default is 24 seconds | Streaming has its own chunk behavior and ignores this setting. Smaller buffered chunks trade memory for repeated context decode and can change output slightly. |
| `cpu_threads` | ABI v6 setting: positive values explicitly choose the talker CPU worker count; zero participates in the ABI v8 talker/codec split from the detected CPU budget | The server adapter can pass an explicit count, but server-owned topology selection and CPU-ID reporting are not implemented. |
| `use_fa` | Enables fused flash attention when a GPU backend exists | CPU path uses the F32 manual attention path; this is not a useful CPU tuning knob. |
| `clamp_fp16` | Adds FP16-range clamps for GPU numerical handling | GPU-specific; keep disabled for this CPU-only service. |

## Synthesis and voice controls

`qt_tts_default_params` provides these defaults: random seed (`-1`), maximum
2,048 generated tokens, sampling enabled, temperature `0.9`, top-k `50`, top-p
`1.0`, repetition penalty `1.05`; subtalker sampling initially mirrors the
main sampling settings. These are engine defaults, not necessarily suitable
public server defaults. The product should preserve native defaults unless a
future configuration is deliberately designed and documented.

| Setting | What it controls | Notes |
|---|---|---|
| `text` | Required input text | Per turn; empty text is invalid. |
| `lang` | Language hint; `NULL` means model inference/auto | Per turn or server default. Supported language names follow Qwen3-TTS. |
| `instruct` | Style instruction | Required for VoiceDesign, optional for CustomVoice, rejected for Base. |
| `speaker` | Named voice in a CustomVoice model | Valid only when the loaded model has named speakers. The API can enumerate them with `qt_n_speakers` and `qt_speaker_name`. |
| `ref_audio_24k` | Mono float32 reference audio at 24 kHz | Base-model voice cloning. Mutually exclusive with `speaker`; the caller owns the buffer for the synthesis call. |
| `ref_text` | Transcript for reference-audio ICL mode | Requires reference audio or pre-encoded codes. Transcript privacy belongs to the server. |
| `ref_spk_emb`, `ref_codes` | Pre-extracted speaker embedding and codec codes | Avoids re-extracting conditioning each turn. The server must own caching, invalidation, and memory lifetime. |
| `seed` | Reproducible sampling seed; `-1` resolves randomly | Useful for diagnostics/reproduction. |
| `max_new_tokens` | Upper limit on generated audio tokens/frames | Bound it as a server resource control; it is not a text-length limit. |
| `do_sample`, `temperature`, `top_k`, `top_p`, `repetition_penalty` | Main talker sampling | Per-turn overrides should be validated and bounded by the server. |
| `subtalker_*` | Sampling controls for acoustic code prediction | Separate from the main talker; expose only if product behavior needs it. |
| `onset_silence_ids`, `onset_silence_ban_frames` | Optional suppression of known leading-silence tokens | Only supported for Base x-vector mode; rejected for unsupported modes. Do not expose without model-specific validation. |
| `dump_dir` | Intermediate tensor dump destination | Debug only and slows inference. Keep disabled in normal service operation. |

The API also has `qt_extract_voice_ref`, which accepts mono float32 24 kHz
audio and returns malloc-owned speaker/code buffers. `qt_voice_ref_free` releases
them. The speaker encoder is lazy-loaded on the Base path; the smoke run
observed it loading on the first reference extraction. This supports a server
conditioning cache, but the cache key, persistence, and privacy rules are
server responsibilities.

## Audio output and streaming

The engine returns mono float32 PCM at 24 kHz. In buffered mode, `qt_synthesize`
fills a malloc-owned `qt_audio`; call `qt_audio_free` to release it. In
streaming mode, set `on_chunk`: the callback receives decoded mono float PCM
chunks valid only for the callback duration, and the output buffer remains
empty on success.

The streaming callback emits an initial short chunk for low time-to-first-audio,
then grows the chunk width up to eight frames and flushes the remainder at EOS
or the token limit. This callback chunk is decoded audio, not the same thing as
one internal model frame. A server forwarding callback data to a network queue
must copy or consume it before the callback returns. It must not block the
engine callback on socket I/O.

The model codec hop is 1,920 samples at 24,000 samples/second: one model frame
represents 0.08 seconds, or 12.5 frames/second. For example, 41 frames produce
about 3.28 seconds of audio. The private server protocol may choose signed
16-bit PCM, but the wrapper must explicitly convert from the engine's float32
output and document byte order and framing.

## Cancellation and errors

The engine supports cooperative cancellation through `qt_cancel_cb`. It polls
the callback at the top of each autoregressive decode step, approximately once
per model frame (around 80 ms). Returning false from `on_chunk` also aborts
synthesis and returns `QT_STATUS_CANCELLED`.

This is not an immediate interruption of every operation: a callback is
observed at polling points, and work currently inside a decode/codec operation
may finish before cancellation takes effect. The server still needs to stop
accepting turn input, fence queued output, and ensure it emits no audio after a
successful cancel acknowledgement. Disconnect handling and that output fence
are not supplied by the engine.

Status values are `QT_STATUS_OK`, `QT_STATUS_INVALID_PARAMS`,
`QT_STATUS_MODE_INVALID`, `QT_STATUS_GENERATE_FAILED`, `QT_STATUS_OOM`, and
`QT_STATUS_CANCELLED`. Read `qt_last_error` immediately after a failure; its
message storage is thread-local and can be replaced by a later failing call on
the same thread.

## Logging and performance diagnostics

`qt_log_set` accepts a process-global callback for DEBUG, INFO, WARN, and ERROR
messages. The callback can be invoked from any engine thread and must be
reentrant. `qt_last_error` supplies the associated error detail for failures.
The server should adapt native messages into concise Docker stdout/stderr logs;
it should avoid per-frame noise at normal log levels and should not block an
inference callback while writing logs.

The CLI reports detailed load and synthesis timings, including prompt build,
prefill, first-frame latency, talker decode, code predictor, codec decode,
total generation time, frame count, audio duration, and RTF. These detailed
timings are useful for benchmarks. Production server logs should summarize a
turn rather than copy every low-level CLI/engine line.

The engine now exposes `cpu_threads` (ABI v6) and `cpu_codec_threads` (ABI v8).
When both are zero, it detects distinct physical cores in the Linux process
affinity set, caps that budget by a visible cgroup v1/v2 quota, and splits the
result between talker and codec workers. A positive value overrides one side
of that split; if both are positive, their sum may exceed the detected budget
and the engine logs a warning. If topology detection fails, it falls back to
half the logical CPU count. Existing older ABI callers remain accepted. The
engine chooses worker counts but does not report the selected CPU ID set or pin
workers to those IDs. This is not yet the server's required topology policy.

The local runtime checks logged selected talker and codec counts. These confirm
the automatic split on the tested host, not CPU placement or behavior under
all nested container quota/cpuset layouts. The server may override both counts
through the native adapter, but has not yet implemented its own validated
topology policy.

Other fixed values found in the implementation are not general CPU-thread
limits. For example, the talker KV cache is currently allocated for 4,096
positions, and request generation is separately capped by `max_new_tokens`.
The cache size is tied to graph/cache construction and is not an init setting;
raising it requires a deliberate memory-capacity/API change. The server should
validate the prompt plus requested generation budget against that context
capacity rather than silently removing the bound. Graph-node counts and tensor
dimensions are implementation/model-shape constraints, not operator resource
controls.

When `max_batch > 1`, the engine starts a worker and internally queues
concurrent calls FIFO. The queue is not documented as bounded. In single
sequence mode (`max_batch <= 1`), concurrent callers serialize under an engine
mutex. The server must enforce its own bounded admission policy and avoid
thread oversubscription across inference and network work.

## Resource bounds and fixed implementation choices

The audit found a mixture of operator controls, fixed engine sizing, and
unbounded caller responsibilities. Do not remove model-correctness bounds just
to make the engine appear unlimited; let the server choose budgets and reject
requests before they exceed the engine's supported capacity.

| Resource or behavior | Current engine behavior | Server implication |
|---|---|---|
| CPU worker count | ABI v8 zero settings split the detected process-visible physical-core/quota budget between talker and codec; positive counts override a side of the split. | The server still needs to validate/report its chosen physical CPU set and effective budget. Explicit overrides can oversubscribe. |
| CPU affinity | ggml creates its worker pool with default affinity; `cpu_threads` sets count, not a CPU-ID mask. | Docker cpusets/affinity should constrain where workers run. If exact physical-core placement matters, server/deployment must provide that cpuset; the thread-count override alone cannot pin workers. |
| Memory ceiling | No engine-level RAM budget or allocation ceiling was found. ggml allocates model weights, KV caches, graph/work buffers, and generated audio through backend/system allocation. Allocation failures become load/generation errors where caught. | Docker memory limits are the outer guard. Server should report OOM distinctly, avoid concurrent context duplication, bound requests and generated audio, and estimate memory per model/batch setting. |
| Model contexts | Every `qt_context` owns its backend pair, weights/runtime state, tokenizer, and caches. Separate contexts can run concurrently but duplicate substantial memory. | Load one context for the normal single-model service. Do not create a context per connection or turn. |
| Talker context | The talker KV cache is hard-sized to 4,096 positions at initialization. Prefill above it fails. | Keep effective prompt plus generation within capacity. The cache length is not currently an init parameter; increasing it requires memory and graph/cache sizing work plus validation. |
| Predictor context | The code predictor cache is sized to the loaded number of code groups; the documented pipeline uses one frame of sub-steps per slot. | This is model-shape sizing, not a server-adjustable text context. |
| Batch slots | `max_batch` sizes KV sets and codec stream state; memory grows with the number of slots. Values above one start an internal worker. | Keep this explicit and benchmarked. It is not a free throughput switch; admission queueing still belongs to the server. |
| Engine request queue | In batch mode the internal FIFO queue has no documented maximum. In single-sequence mode, concurrent calls wait on a mutex. | Enforce bounded admission in the server before calling `qt_synthesize`; do not rely on the engine queue for backpressure. |
| Generated length | `max_new_tokens` is a request field with a default of 2,048, not a hard compile-time ceiling. Output vectors reserve based on it. | Set and validate server defaults/maxima so callers cannot request excessive memory or CPU time. Also account for the 4,096-position talker context. |
| Input text/reference audio | The public API takes caller-owned buffers and lengths but does not publish a server-oriented maximum text or reference-audio duration. The CLI reads all stdin/reference data into memory. | Server must enforce byte, decoded sample, duration, and queue limits before allocation or inference. |
| Buffered audio output | `qt_audio` allocates the complete float32 result. | Prefer the streaming callback for server turns; if buffering is used, cap output duration and memory. |
| Streaming callback | The callback buffer is valid only during the callback. With batching, it runs on the engine worker; blocking the callback stalls all batched requests. | Copy/transfer to a bounded output queue promptly. Never perform blocking socket writes in the callback. |
| Native codec chunking | `codec_chunk_sec` affects buffered decode; streaming uses its own progressive chunks. | Do not tune the buffered option expecting it to change the streaming path. |
| Backend selection | `GGML_BACKEND` can force a backend by name; the vendored engine CMake disables GPU backends and builds CPU, with optional BLAS. | The server runtime core exposes `SURA_BACKEND=cpu|blas` and maps it to the engine during initialization; see [interface reference](interface-reference.md). |
| GGML diagnostics variables | ggml contains internal debug environment variables, plus backend-specific tuning variables. | Do not expose every upstream debug knob in the server `.env`; support only documented server settings and keep low-level diagnostics for development. |

The ggml CPU backend also has compile-time instruction-set, OpenMP, and
architecture options. These affect the binary build, not the server's runtime
`.env`. A binary built with host-specific native instructions may not run on a
different CPU; release builds must choose and document a supported CPU baseline.
No source-level memory cap is a substitute for Docker's memory limit and
server-side bounded work.

## CLI options versus server settings

The `qwen-tts` executable is a development tool, not the server. It adds
command-line conveniences such as choosing WAV output format (`wav16`, `wav24`,
`wav32`), output path, stdin input, line-by-line synthesis, API flags, and a
development-only `--threads <n>` override for controlled CPU benchmarks. The
server should call the C API directly; it should not shell out to this CLI for
each turn.

Build-time `GGML_*` CMake options (CPU instruction variants, OpenMP, sanitizers,
LTO, and similar switches) affect how the native libraries are compiled. They
are not runtime `.env` controls. The vendored parent CMake disables GPU
backends. Runtime environment configuration for `sura-server` is not
implemented yet.

## Local verification performed

The following checks have been run in this workspace:

1. CPU `ggml` configured and compiled with `GGML_BUILD_TESTS=OFF` and
   `GGML_BUILD_EXAMPLES=OFF`, because those source directories are absent from
   the trimmed vendored tree.
2. `qwen-core`, `qwen-tts`, and `test-abi-c` compiled against the current
   `third_party/qwentts.cpp/ggml/` source, including the ABI v6 CPU thread
   override.
3. The compiled `qwen-tts` CLI loaded the available 0.6B Base talker and
   tokenizer GGUF files, extracted conditioning from the licensed default
   neutral WAV, and generated a valid 24 kHz mono signed 16-bit WAV.
4. That one local run generated 41 frames / 3.28 seconds of audio in about
   4.44 seconds, with approximately 147 ms to first frame codes and 1.355 RTF.
   This is not time to first decoded audio. These are machine-specific
   observations, not a reproducible cross-machine claim.

Build artifacts and the generated WAV were placed in `/tmp`. No local model or
persona assets were copied into the source tree. No `sura-server` executable,
network protocol, or server observability module has been implemented yet.

## Server integration checklist

- Load one `qt_context` at startup and keep it resident until shutdown.
- Validate model compatibility and persona assets before reporting ready.
- Keep `max_batch` and server admission behavior deliberate; bound requests
  before they reach any engine queue.
- Convert WAV references to mono float32 24 kHz, and cache reusable extraction
  results with documented invalidation and persistence behavior.
- Use `on_chunk` for streaming; copy callback buffers into a bounded queue and
  let a separate I/O loop send them.
- Coordinate cooperative engine cancellation with server-side input/output
  fencing before acknowledging cancel.
- Map engine statuses to stable server errors and preserve useful diagnostics.
- Capture native logs without blocking inference; keep normal container logs
  readable and low-noise.
- Implement container-aware physical-core selection explicitly; the current
  engine heuristic does not satisfy that requirement by itself.
- Keep one model context resident; bound input bytes, reference duration,
  generated tokens/audio, active turns, and callback/output queues in the
  server because the engine does not provide application-level limits for them.
- Benchmark first-audio latency, RTF, throughput, and peak memory with the
  same model, persona, text, CPU allocation, and build settings.

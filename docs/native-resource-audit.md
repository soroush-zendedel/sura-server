# Native engine resource audit

This report records resource controls and limits found in the pinned
`qwentts.cpp` and vendored CPU `ggml` source. It explains which choices belong
to the inference engine, which belong to `sura-server`, and which belong to
Docker. It is an engineering audit, not a claim that every possible hardware
combination has been runtime-tested. Product requirements and acceptance
criteria remain in the project [`README.md`](../README.md); the broader API
inventory is in [`qwentts-capabilities.md`](qwentts-capabilities.md).

## Summary

`qwentts.cpp` supplies inference and tensor execution. It does not impose a
general RAM ceiling, validate server-sized requests, or enforce Docker resource
budgets. The server and container must provide those controls.

The engine now accepts an explicit CPU thread count through the appended ABI v6
`qt_init_params.cpu_threads` field. A positive value goes to the ggml CPU
backend. Zero auto-detects distinct physical cores from Linux affinity and
topology, then caps that count by a visible cgroup v1/v2 CPU quota. If topology
is unavailable it falls back to half the logical CPU count. The server can
still override the count. The engine does not pin each worker to a physical CPU
ID, so strict no-SMT placement requires deployment affinity or future worker
affinity support.

Some limits are tied to model correctness and fixed allocation. In particular,
the talker KV cache has 4,096 positions, while each request supplies
`max_new_tokens`. The server should validate prompt and output budgets against
the cache capacity. Increasing it requires explicit cache sizing, memory
analysis, and runtime validation; simply deleting the check would not add safe
capacity.

## Findings by resource

| Resource | Engine behavior | What the server or deployment must do |
|---|---|---|
| CPU thread count | ABI v6 accepts a positive override; zero counts distinct physical cores in Linux affinity/topology and caps by visible cgroup quota. Fallback is `hardware_concurrency()/2`. | Default now selects the available physical-core worker count. Server can override and should log the selection. |
| CPU placement | Automatic detection counts physical cores, but ggml worker-pool initialization retains default affinity; the API override changes count only. | Use Docker cpusets/host affinity to restrict placement when strict physical-core-only execution is required. A quota limits CPU time but does not pin workers. |
| CPU quota awareness | qwentts now reads common cgroup v2 `cpu.max` and v1 quota/period files; nested/unusual cgroup layouts may not expose those standard paths. | Verify container behavior on supported deployment. A future server override can provide the effective count when detection is unavailable. |
| Model RAM | Model tensors are allocated through ggml backend buffers; there is no engine `max_ram` parameter or application-level memory budget. | Set Docker memory limits, report allocation failures clearly, and avoid loading duplicate contexts. |
| Runtime work memory | Graph arenas, scheduler buffers, codec state, KV caches, and temporary tensors are allocated during init and synthesis. No single global memory budget was found. | Estimate peak memory for the chosen model, context, batch, and output mode; verify under the intended Docker limit. |
| Context length | `pipeline_tts_load()` allocates the talker KV cache for 4,096 positions. Prefill/decode paths reject work beyond the cache. | Bound text and generated token budgets so prompt plus generation fits. Treat increasing context as an engine change, not an `.env` tweak. |
| Predictor context | The code predictor cache is sized from the loaded model's code-group count; the predictor runs its fixed per-frame substeps. | This is model-shape behavior, not a generic capacity setting. |
| Generation length | `max_new_tokens` defaults to 2,048, but the parameter is request-configurable and vectors reserve based on it. | Set a server maximum and reject larger requests before inference to cap CPU time and output memory. Also account for the 4,096-position context. |
| Batch slots | `max_batch` controls concurrent slots and scales KV cache and codec stream state. Values over one start a worker. | Keep one slot initially unless measured throughput justifies more; account for the memory multiplier and callback threading changes. |
| Waiting synthesis calls | With `max_batch <= 1`, calls serialize on an engine mutex. With batching, calls enter a FIFO queue with no documented bound. | Enforce bounded admission and return busy/backpressure before calling into an unbounded internal queue. |
| Text input | The API requires a nonempty string but defines no server-friendly maximum byte/token length. | Bound request bytes, tokenized prompt size, and aggregate queued text. Validate prompt plus generation against 4,096 positions. |
| Reference audio | The API accepts a pointer and sample count but has no published maximum duration. The CLI reads reference WAV data fully. | Bound upload bytes, decoded duration, sample count, and concurrent conditioning work before allocating. |
| Voice conditioning | Base-model speaker encoder loads lazily on reference extraction. `qt_extract_voice_ref` returns caller-owned buffers; no cache is provided. | Cache validated embeddings/codes where useful, bound cache size, define invalidation, and keep personal recordings/transcripts private. |
| Buffered output | `qt_audio` owns a full float32 result allocated by synthesis. | Prefer streaming for server turns; otherwise cap duration and account for full output memory. Always call `qt_audio_free`. |
| Streaming output | Callback samples are valid only until callback return. Blocking callback code stalls inference; in batch mode it runs on the engine worker. | Copy/transfer to a bounded queue quickly and send from an independent I/O loop. Define overflow/backpressure behavior. |
| Buffered codec chunks | `codec_chunk_sec` affects buffered decode only. Smaller chunks reduce peak decode memory to a floor but repeat left-context work and introduce a small residual. | Do not tune it expecting impact on streaming decode. Benchmark quality, latency, and memory if buffered mode is used. |
| Backend choice | `GGML_BACKEND` can force a registered backend. This project's CMake disables GPU backends and enables BLAS by default. | The runtime core exposes `SURA_BACKEND=cpu|blas`; do not expose unrelated upstream backend switches. See the [interface reference](interface-reference.md). |
| Build CPU features | ggml build options select instruction sets, OpenMP, LTO, sanitizers, and architecture-specific code. | These are build/package decisions, not runtime `.env` settings. Document CPU baseline so binaries run on supported hosts. |

## Why these bounds should not all be removed

Resource policy should be owned by `sura-server` and Docker, but model shape
and algorithmic correctness still impose capacity requirements. A larger
context means larger K/V tensors and more memory bandwidth. More batch slots
multiply per-sequence state and change callback threading. Higher output limits
consume more CPU time and audio memory. Removing a check without making those
allocations configurable and validating the resulting runtime would turn a
clear failure into excessive memory use or an invalid graph.

The useful separation is:

- **Engine capabilities:** explicit CPU thread count, model load, synthesis,
  stream callback, cancellation polling, status codes, native logs.
- **Server policy:** physical-core selection, input/output limits, active-turn
  admission, queue bounds, context budgeting, persona/cache policy, protocol
  errors, and observability.
- **Docker policy:** CPU quota/cpuset, RAM limit, restart behavior, filesystem
  persistence, and stdout/stderr log collection.

## Environment and configuration implications

An `.env` file can provide server startup defaults such as model paths,
persona/cache paths, physical-core count override, log level, and bounded queue
sizes once those settings are implemented. It cannot itself change values
that the engine API does not expose. For example, the server must read its
thread setting and place it in `qt_init_params.cpu_threads`.

Docker CPU and memory limits should remain Docker resource settings. CPU quota
is a scheduling budget, while a cpuset is a placement restriction; they are
not interchangeable. To meet the physical-core-only requirement, deployment
must make an allowed set of physical cores available, and server-side topology
selection must avoid SMT siblings in that set. If only a quota is specified,
the server must choose a documented conservative worker count within that
budget; benchmark it on the target host.

Low-level ggml environment variables such as debug flags and backend-specific
tuning knobs exist in the source. They are not a stable `sura-server` config
surface and should not all be forwarded to end users. The server should expose
only settings it validates, documents, and can support.

## Source evidence

- [`qwen.h`](../third_party/qwentts.cpp/src/qwen.h): `qt_init_params`,
  `cpu_threads`, `max_batch`, codec chunk setting, synthesis parameters,
  streaming/cancel callback contracts, and output ownership.
- [`backend.h`](../third_party/qwentts.cpp/src/backend.h): CPU thread fallback,
  Linux physical-core/visible-quota auto-detection, explicit thread override,
  backend initialization, and `GGML_BACKEND`.
- [`qwen.cpp`](../third_party/qwentts.cpp/src/qwen.cpp): ABI-version-gated
  reading of `cpu_threads`, single-sequence locking, and batch FIFO enqueue.
- [`pipeline-tts.cpp`](../third_party/qwentts.cpp/src/pipeline-tts.cpp):
  `max_batch`-scaled state, scheduler sizing, 4,096-position talker cache,
  predictor cache, and per-request output reservations.
- [`kv-cache.h`](../third_party/qwentts.cpp/src/kv-cache.h): K/V allocation
  formula and memory reporting.
- [`ggml/CMakeLists.txt`](../third_party/qwentts.cpp/ggml/CMakeLists.txt):
  CPU backend and build-time feature options.

## Verification still needed

The source audit and local smoke runs do not establish peak resource use or
best thread count across hosts. Before release, measure the target model and
persona under the actual container CPU/memory constraints. Record hardware,
cpuset, quota, physical-core selection, thread count, peak RSS, time to first
frame codes, true time to first audio callback, total generation time, RTF,
and output validity. Also exercise large text/reference requests, maximum
generated duration, busy admission, queue overflow, OOM
diagnostics, cancellation, and container restart behavior.

After adding the automatic CPU selection, `qwen-core`, `qwen-tts`, and
`test-abi-c` rebuilt successfully. A local synthesis smoke run selected six
threads on the six-physical-core host, completed with valid WAV output, and
reported 128 ms to first frame codes, 2.56 seconds of audio, and 1.359 RTF. The
engine metric is recorded before codec audio is available, so it is not true
time to first audio in buffered mode. This confirms
initialization and synthesis with the new default on this host; it does not
prove all six cores were saturated or validate cgroup quotas on Docker.

A controlled local comparison then used the development CLI's explicit
`--threads` override with the same model pair, neutral reference, input text,
and seed on both runs:

| Setting | Frames / audio | Engine time | RTF | First frame codes | Process CPU | Peak RSS |
|---|---:|---:|---:|---:|---:|---:|
| 6 workers (physical-core count) | 59 / 4.72 s | 6.204 s | 1.314 | 143.3 ms | 515% average | 3,019,024 KiB |
| 12 workers (logical CPU count) | 59 / 4.72 s | 6.916 s | 1.465 | 161.6 ms | 1,001% average | 3,016,252 KiB |

Both outputs were valid mono 24 kHz, 16-bit PCM WAV files. On this single
controlled run, using 12 workers raised measured CPU utilization but made
generation about 11.5% slower than six workers, with a slower first-code time
and similar peak memory. This supports the physical-core-only default for this
host/model workload; repeat measurements are required before generalizing.
The CLI `--threads` flag is a development benchmark control, not a
`sura-server` runtime setting.

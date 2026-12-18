# Streaming talker and codec parallelism design

**Status: overlap prototype implemented; runtime acceptance remains open.**
This document records the engine controls, implementation, measurements, and
remaining verification. Project requirements and release acceptance criteria
remain in the [main README](../README.md). These engine controls are
development controls, not server configuration.

Current implementation status and build evidence are recorded in
[streaming-parallelism-progress.md](streaming-parallelism-progress.md).

Implementation work and verification notes are tracked in
[`streaming-parallelism-implementation.md`](streaming-parallelism-implementation.md).
This design remains authoritative for requirements and acceptance criteria.

## Purpose

Speech synthesis has two expensive stages:

1. The **talker** predicts speech codes a frame at a time. The code predictor
   fills in the remaining codebooks for each frame.
2. The **codec** turns those codes into PCM audio that can be played.

The earlier Sura CPU runtime had separate controls for talker and codec
workers, plus a control for grouping frames into streamed audio chunks. Its
benchmark configuration used 4 talker threads, 6 codec threads, and
`cpu_stream_frames=4`. This is a useful experiment to reproduce, not a
configuration that can be copied into the current engine unchanged.

The aim is to learn whether codec work can overlap with later talker work and
whether stream chunk sizing can improve throughput without making first audio
or cancellation too slow. The design must respect the server's total physical
CPU budget.

## What the earlier benchmark establishes

The supplied pre-prune streaming report recorded three successful runs with
`cpu_threads=4`, `cpu_codec_threads=6`, `cpu_stream_frames=4`, and a 1,000 ms
startup buffer. It reported median RTF 1.0617, median first-byte latency
405 ms, and approximately 80% system CPU use. Every run reported zero
predicted audio underruns. Voice setup took 6.08 seconds and engine
initialization took 1.18 seconds.

These results show that the old runtime configuration is worth investigating.
They do **not** show that 4+6 threads or a four-frame chunk caused the result:
there was no comparison run with different thread splits or chunk sizes, the
generated durations varied, and the per-stage talker, predictor, and codec
timings were absent. Callback copying and queue insertion together accounted
for only a few milliseconds per run, so wrapper queue overhead does not look
like the main cost in that report.

Keep the old benchmark as a performance target, not as evidence that its
settings will be faster in the current engine. Its first-byte measurement is
also not the same metric as the current buffered CLI's time to first frame
codes.

## Recent cross-project comparison

A local comparison on 2026-12-17 used the same Intel Core i5-10500T, Q4_K_M
talker and codec, licensed neutral reference WAV, English text, and native
sampling defaults. Each path had one warm-up and three measured runs. The
Python Sura path used its native extension with the old 4 talker / 6 codec
worker split and four-frame stream setting. The C++ CLI used six workers, once
with the CPU backend and once with OpenBLAS selected and capped at six BLAS
threads.

| Path | Measured RTF values | Median RTF |
| --- | --- | ---: |
| Python Sura native extension, 4 + 6 workers | 1.065, 1.085, 1.048 | 1.065 |
| C++ CLI, CPU backend, 6 workers | 1.356, 1.348, 1.332 | 1.348 |
| C++ CLI, OpenBLAS backend, 6 workers | 1.386, 1.382, 1.416 | 1.386 |

This check makes codec overlap a concrete performance hypothesis: the Python
median RTF was about 21% lower than the C++ CPU CLI median, and about 23% lower
than its OpenBLAS median. BLAS selection did not close the gap in these runs.
It is not a controlled proof that overlap caused the difference. The Python
extension reported qwentts.cpp revision `4d80a09`; the current C++ tree reports
`56c2a0b`. Sampling was unseeded, generated lengths varied, and worker affinity
was not pinned. The old 4+6 configuration also requests ten workers on a
six-physical-core host. The server executable is not implemented yet, so the
current C++ CLI served as the engine proxy. These numbers are directional
evidence for the prototype, not a release performance claim.

The comparison used an ad hoc inline harness and transient build directories;
there is no checked-in command that reproduces these exact runs yet. The first
implementation phase below must turn this comparison into a checked-in,
repeatable streaming benchmark before using it to accept a performance change.

The C++ CLI's repeated `--stream-by-line` experiment completed its first
utterance and then crashed before the remaining lines completed. This must be
understood and fixed or isolated before that CLI mode can serve as a reliable
multi-utterance streaming baseline. The successful C++ RTF measurements used
separate buffered CLI processes; they do not measure first-audio latency.

## What Python `async` did and did not do

The earlier Python server used async tasks for WebSocket receive/send and
request coordination, and a background `threading.Thread` for synthesis so
the event loop was not blocked by native inference. The Python `QwenCpuEngine`
passed `cpu_codec_threads` and `cpu_stream_frames` into a CPU native extension.
The archived CPU scheduling guide describes a positive codec-thread count as
creating an independent native decoder pool. Thus Python `async` kept network
work responsive; the codec/talker overlap came from native worker threads,
not from `async def` making CPU-bound Python code run in parallel.

That distinction applies to the C++ service too. An async C++ WebSocket loop
can keep sockets responsive, but it does not by itself overlap two CPU
inference stages. The native runtime needs the worker/queue design below.

## Current engine behavior

Before the overlap prototype, the `qwentts.cpp` streaming path ran codec work
synchronously on the engine worker. The current prototype stages generated
codes into an owned bounded codec-executor command when a chunk is ready. The
talker can then advance while the codec worker computes and dispatches earlier
audio. The existing graph-width ramp and cross-lane batching are retained. The relevant flow
and chunk ramp are in [`pipeline-tts.cpp`](../third_party/qwentts.cpp/src/pipeline-tts.cpp);
the codec graph and stream-state ownership are in
[`pipeline-codec.h`](../third_party/qwentts.cpp/src/pipeline-codec.h) and
[`pipeline-codec.cpp`](../third_party/qwentts.cpp/src/pipeline-codec.cpp).

The engine initialization API has `cpu_threads`, `cpu_stream_frames`, and
`cpu_codec_threads` fields (ABI v6, v7, and v8 respectively). The streaming
width cap and separate codec `BackendPair` are active. Zero thread settings
are now split from the process-visible physical CPU budget; positive settings
override that allocation. Each graph can use multiple backend workers, so
thread counts describe pools, not total process threads. CPU/BLAS concurrency
and actual physical affinity still require runtime measurement.

For streamed decoding, the current chunk-width ramp starts with 1 frame, then
grows through 2 and 4 to a maximum of 8. At 12.5 code frames per second, those
widths represent about 80, 160, 320, and 640 ms of audio. The code also batches
active codec lanes together for graph execution. The configurable cap changes
the maximum ramp width without changing lane batching. For accepted cap values
1, 2, 4, and 8, the ramp grows through the available powers of two up to that
cap.

The public callback receives PCM after decode and does not expose predicted
codes. Therefore the handoff is implemented inside the pinned qwentts engine,
as allowed by the documented narrow engine-change exception. The executor
owns codec operations and invokes callbacks on its thread. See the [qwentts
capability inventory](qwentts-capabilities.md) and the [optional performance
controls note](optional-performance-controls.md).

## Proposed implementation

Treat the work as independently testable changes. The stream-width control
has been implemented and measured synchronously. Separate backend ownership
and the first bounded asynchronous executor have been implemented. Runtime
correctness and performance acceptance remain outstanding. Keep width fixed
while measuring overlap so results remain attributable.

### A. Configurable streaming chunk width

The engine implements `cpu_stream_frames` as the maximum codec chunk width,
restricted to graph widths it builds: 1, 2, 4, or 8 frames. It preserves the
early-audio ramp up to the configured cap:

| Cap | Proposed startup and steady cadence |
| ---: | --- |
| 1 | 1, 1, 1, ... |
| 2 | 1, 2, 2, ... |
| 4 | 1, 2, 4, 4, ... |
| 8 | Current behavior: 1, 2, 4, 8, 8, ... |

This gives the old value `4` a precise meaning in this engine: keep the
first-frame flush, then cap steady batches at four frames. This is a proposed
mapping, not proof that the old runtime used identical ramp semantics. The
default should preserve today's maximum of eight until tests show a better
choice. Reject unsupported values instead of silently rounding them.

This setting changes batching and callback cadence; it does not allocate
threads or make codec work concurrent. The recorded three-run measurements
appear in Implementation progress below. They do not establish a meaningful
winner, so the eight-frame default remains.

### B. Separate talker and codec workers

The intended data flow is:

```mermaid
flowchart LR
    T[Talker and code predictor] -->|owned frame codes, ordered| Q[(Bounded frame queue)]
    Q --> C[Codec worker and codec state]
    C -->|ordered PCM chunks| O[Callback to server output queue]
    Q -. full: wait for capacity .-> T
```

In a simplified model, the current serial path pays for talker plus predictor
and codec work in sequence. Once the queue is flowing, an overlapped path can
approach the slower of those two stage groups, plus prompt setup, queue work,
and final drain. This is only an upper-bound intuition: both workers compete
for the same physical cores and memory bandwidth, so contention can erase the
saved wall time. If the codec is slower, it sets the pace; the talker will
eventually wait on the bounded queue. The prototype must measure the whole
turn, not infer a win from simultaneous activity alone.

The prototype uses one long-lived codec worker per model context. It owns **all** codec
operations: stream reset, reference priming, state snapshot/restore/copy, code
decode, and stream retirement. The talker/inference worker remains the sole
owner of talker and predictor state. After code prediction, it publishes an
immutable code-frame record to a bounded handoff queue and continues to the
next talker step while the codec worker decodes earlier frames. Do not create
one operating-system thread per frame, turn, or codec call; that would add
scheduling churn and make shutdown harder to reason about.

Each handoff record needs enough identity to preserve order and retire work
safely:

- turn/job serial and active batch lane;
- monotonically increasing frame sequence for that lane;
- codebook count and the owned code values for one frame;
- end-of-stream or terminal status when applicable.

The queue must own its code storage. It must not hold pointers into
`TtsSlot::all_codes`, `codec_pending`, or any producer vector that can move,
resize, or be reused before decode finishes. Bound capacity in **frames**, not
just queue items, because one item may later contain several frames or lanes.
Start with a small measured capacity; the exact limit is open. When it is
full, the talker waits on a condition variable and resumes when the codec
worker releases capacity. Never drop codes or grow an unbounded queue.

The codec worker should assemble available frame records into the existing
1/2/4/8 graph widths and preserve cross-lane batching where possible. Its
callback dispatcher must emit chunks in frame order for each lane. Keep
callback execution on the codec worker initially so the PCM buffer remains
owned until delivery returns; require the callback to be bounded and
nonblocking. If network delivery can block, the server's own bounded outbound
queue should accept/copy the PCM and return promptly. Measure that copy before
considering another worker.

The two pipelines need independent backend execution state and thread settings
before graph execution can overlap. Today `qt_context` owns one `BackendPair`
and `pipeline_tts_load()` passes it to the talker, predictor, and codec; each
pipeline builds its own scheduler, but the backend objects and CPU thread
setting are shared. Do not run two schedulers concurrently on those shared
handles or mutate their thread settings during compute. The first safe spike
should allocate a separate codec `BackendPair`, load and run the codec on it,
and leave the talker/predictor pair unchanged.

Independent backend ownership may require loading or storing codec weights a
second time. Measure resident memory and initialization time before selecting
that design for production. Sharing immutable weight storage between two
backend schedulers could reduce duplication, but it is an open option that
must be proven safe for the pinned ggml allocator, tensor lifetime, and graph
execution. Also verify BLAS and CPU fallback thread controls: some BLAS thread
settings can be process-global, which would prevent truly independent worker
counts even with separate ggml backend objects. The engine context must own
both execution paths and release each exactly once on success, partial init
failure, queued-error unwind, cancellation, and shutdown.

Initially serialize voice extraction and other codec operations with codec
worker ownership. Do not let a reference-encoding call use the codec scheduler
while a streaming decode is active. The server currently admits one active
inference turn, but the engine's `max_batch` mode supports several lanes; the
implementation must retain correct lane batching or explicitly reject that
mode until it has been tested.

Completion and cancellation need explicit barriers:

- On normal end, drain queued codes, flush the codec's partial final chunk,
  deliver all audio callbacks in order, and only then complete the turn.
- On cancellation, stop accepting codes for that turn, discard its queued
  output, and fence any in-flight codec result so it cannot call back after the
  cancellation acknowledgement. Wait for in-flight native work if the backend
  cannot interrupt it.
- On decode failure or shutdown, wake both workers, stop queue waits, preserve
  the first useful error, and join the codec worker before freeing schedulers,
  backends, weights, or callback data.
- For multi-lane batches, cancellation of one lane must not lose or reorder
  audio belonging to another lane in the same codec compute.

Cancellation acknowledgement belongs after the codec worker has fenced that
turn: no queued or in-flight PCM callback for the cancelled turn may run after
the acknowledgement. The talker can stop at its existing cancellation poll,
but a codec graph already executing may not be interruptible. In that case,
mark its result stale, wait for the graph to return, discard its audio, and
only then report cancellation complete. Document the latency this puts on
cancel. A bounded queue also needs a cancellation-aware wait so a producer
blocked by backpressure can wake and retire promptly.

The engine now exposes the internal `cpu_codec_threads` field in ABI v8 while
keeping `cpu_threads` as the talker/predictor count. Zero values participate
in automatic budget splitting; positive values override it. These are native
development controls, not server settings. Verify old and new ABI callers and
record this behavior against the pinned source revision before release.

## CPU allocation policy

The old 4+6 configuration requests ten workers on a host with six physical
cores and twelve logical CPUs. It is not a physical-core-only allocation. On
this project, benchmark two types of result separately:

1. **Legacy reproduction:** try 4 talker plus 6 codec workers across the
   allowed logical CPUs to reproduce the earlier settings.
2. **Server-budgeted split:** keep the sum of talker and codec workers within
   the container's effective physical-core budget, then compare allocations
   such as 4+2, 3+3, and 2+4 on a six-core host. If independent CPU affinity is
   available, assign disjoint core sets; otherwise report that the pools
   compete for the same cores.

The default must use the server's available CPU budget and must not silently
assume all host CPUs are available inside Docker. Thread totals and effective
affinity/cpuset must be logged at startup. Whether explicit overrides may
exceed the budget remains an open product decision.

## Implementation and verification sequence

1. **Streaming baseline:** build a repeatable harness around the C API callback
   path. First reproduce the one-utterance path and investigate the current
   CLI repeated-line crash. Use identical model files, persona, text,
   sampling settings, seed, frame cap, backend, and CPU affinity for every run.
   Record first frame codes,
   first audio callback, per-stage times, chunk intervals, queue depth, RTF,
   CPU use, RSS, and WAV validity. The buffered CLI benchmark is not a
   substitute for this baseline.
2. **Chunk-width experiment:** implement the cap without a worker split and
   compare 1/2/4/8 with at least three repetitions each. Keep the default ramp
   unless a candidate gives a repeatable benefit without unacceptable first
   audio or callback delay.
3. **Backend isolation spike:** create independent talker and codec backend
   instances and prove sequential results remain valid before running them
   concurrently. Verify whether immutable codec weights can be shared or must
   be duplicated. Check CPU and BLAS builds, backend thread setters, memory
   ownership, voice extraction serialization, and every partial-init cleanup
   path.
4. **Bounded overlap prototype:** implemented as an initial codec executor with
   owned batched-code commands, bounded frame capacity, stable cancellation
   state, and lane retirement barriers. Queue high water and producer wait are
   logged at teardown. Compilation passes; runtime backpressure, turn ordering,
   final flush, cancellation, errors, shutdown, and multiple active lanes still
   need focused validation.
5. **Thread split matrix:** test the legacy 4+6 configuration and
   physical-budgeted splits on the same streaming workload. Compare each
   against one shared worker configuration with the same total thread budget.
   Include a serial-codec baseline and measure both CPU and BLAS selection.
   Use medians and spread; do not keep the feature for a one-run gain.
6. **Adoption decision:** document the winning policy and measured limits.
   Expose settings in the server interface only after the runtime can parse,
   validate, log, and enforce them. Update the main README and
   `docs/interface-reference.md` together when that happens.

## Implementation progress (2026-12-17)

The engine now has an ABI v7 `cpu_stream_frames` initialization field. Values
1, 2, 4, and 8 cap the existing streaming ramp; zero retains the previous
eight-frame maximum. The development `qwen-tts` CLI accepts
`--stream-frames 1|2|4|8`. The server adapter forwards the setting, but no
server process configuration exists yet.

ABI v8 adds `cpu_codec_threads`; zero participates in automatic splitting of
the process-visible physical CPU budget, and positive values override it.
The engine logs selected counts and warns when explicit counts exceed budget.
The talker and codec load on independent backend pairs. Codec weight residency is
therefore duplicated. A one-run release-build smoke with two threads per
backend completed, but this validates sequential isolation only; it is not a
thread split benchmark and does not establish a performance benefit. The
independent scheduler per stream graph also prevents graph allocator resizing
from invalidating another graph's cached tensors.

Real-model verification found and fixed a codec streaming use-after-free.
Previously, cached codec graphs of different shapes reused one backend
scheduler allocator; graph growth could free buffers referenced by another
cached graph. Each cached stream graph now owns its scheduler, released before
its graph context. Before the fix, ASan reported heap-use-after-free in
`ggml_backend_sched_backend_from_buffer`, reached from
`codec_stream_run()` during graph allocation. After the fix, the one-utterance
and two-line callback runs completed with no ASan diagnostic. The two-line
output contained two RIFF headers, one per utterance. The streaming WAV uses
the intentional large live-stream RIFF sizes, so ordinary `wave` duration
parsing is not a suitable validator; check headers and payload framing instead.

The checked-in harness is `python3 tools/streaming-benchmark.py`. For a
repeatable local run, build `qwen-tts`, then provide model, codec, and neutral
reference paths explicitly. It records wall time to first streamed payload,
RTF from engine logs, generated duration, WAV output, process CPU time and
utilization, peak RSS, and queue metrics. Engine logs provide per-stage
timelines. The CLI's first-audio measurement includes process and model startup.

Three seeded release CLI repetitions per cap (1, 2, 4, 8), using the local
Q4_K_M models, licensed neutral reference, four workers, and `Hello there.`,
completed with valid single-utterance live WAV output. Median engine RTF and
observed ranges were:

| Cap | Median RTF | Range |
| ---: | ---: | ---: |
| 1 | 1.857 | 1.847–1.950 |
| 2 | 1.779 | 1.765–1.842 |
| 4 | 1.790 | 1.784–1.873 |
| 8 | 1.780 | 1.758–1.830 |

Measured first audio including process/model startup ranged from 1.56 to 1.61
seconds across these runs. Peak RSS ranged from 2.59 GiB at cap 1 to 2.63 GiB
at cap 8. The small apparent RTF differences are within this three-run spread;
retain cap 8 as the default. Repeated two-line streaming completed and emitted
two RIFF headers. ASan verified the one-line and two-line runs after the
scheduler fix. An independent backend smoke run with two talker and two codec
threads completed; its slower run is expected because the stages are still
sequential and is not a performance result.

After the graph scheduler ownership fix, a second seeded three-run comparison
used the same Q4_K_M model pair, neutral reference, `Hello there.`, cap 8, and
three talker plus three codec threads. The async RTF values were 1.755, 1.648,
and 1.693 (median 1.693); the serialized executor values were 2.187, 2.221,
and 2.206 (median 2.206). Async median RTF was 23.3% lower. First-audio
latencies were 1.634–1.691 seconds async and 1.603–1.666 seconds serialized.
Peak RSS was about 2.63 GiB in both paths. Process CPU utilization averaged
258% async and 221% serialized. Each run generated 0.64 seconds of audio, so
the RTF difference needs longer texts and additional hardware before it can
support a production performance claim.

A long two-lane slow-callback stress run filled the 16-frame queue, measured
13.7 seconds of producer wait, and completed the unaffected lane after the
other lane returned cancellation. The run first exposed an AddressSanitizer
use-after-free caused by talker and code-predictor graphs sharing a scheduler;
those graph families now own separate schedulers. The same stress case then
completed without an ASan report. Decode fault injection, shutdown with queued
work, exact physical CPU ID reporting/cpuset validation, and concurrent
throughput remain open acceptance work (tracked in
[streaming-parallelism-progress.md](streaming-parallelism-progress.md)).

Reproducible focused sanitizer build on this host:

```sh
cmake -S . -B /tmp/sura-stream-asan -DCMAKE_BUILD_TYPE=Debug \
  -DSURA_ENABLE_BLAS=OFF \
  -DCMAKE_C_FLAGS='-fsanitize=address -fno-omit-frame-pointer' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address -fno-omit-frame-pointer' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address'
cmake --build /tmp/sura-stream-asan --target qwen-tts --parallel 4
```

Then pipe fixed text into the built CLI with the local talker, codec, and
licensed neutral reference, using `--seed 41 --threads 4 --stream-frames 4
-o -`; for the repeated-line reproduction also pass `--stream-by-line` and
provide two newline-terminated lines. Both post-fix ASan runs exited zero.
The ASan run is a memory-safety check, not a performance measurement. The
benchmark harness and backend isolation are implemented. A model-lifetime
codec executor accepts owned batched-code commands and can decode while the
talker advances. Stable cancellation state is shared with callbacks, and lane
retirement waits for the executor barrier. Stream reset, restore, reference
priming/snapshot/copy, reference encoding, and buffered codec decode are
serialized through the executor. Queue high water and producer wait are
logged at teardown. Real-model lifecycle and performance checks are recorded
above. Failure injection, exact CPU set reporting, quota/cpuset runtime checks,
and concurrent throughput remain open before production acceptance.

## Cancellation, callbacks, and lane retirement trace

This trace is based on source inspection of `qwen.cpp` and
`pipeline-tts.cpp`. It describes the public request lifecycle and the new
executor fences; runtime behavior remains to be validated.

- `qt_synthesize()` either runs the pipeline synchronously under `gpu_mu`
  (`max_batch <= 1`) or enqueues a stack-owned `TtsJob` and waits until the
  batch worker retires it. In batch mode the caller and its parameter and
  callback data remain live because the call does not return until `job.done`.
- The batch worker owns the `TtsEngine`. Each frame step polls the request's
  cancellation callback before sampling. Cancellation marks the slot finished
  with `QT_STATUS_CANCELLED`; it does not interrupt a graph already executing.
- Streaming code batches are submitted asynchronously. The codec executor
  owns copied codes, PCM, and callback metadata, and lane retirement waits on
  its barrier before state compaction or job completion.
- The callback runs on the codec executor thread for both batch and
  single-sequence synthesis. The PCM pointer remains valid only during the
  callback; a blocking callback stalls all work queued to that executor.
- `qt_free()` sets `stop`, wakes the batch worker, and joins it. The worker
  continues processing queued and active work until both drain; teardown then
  frees the pipeline and backend pairs. Voice extraction takes `gpu_mu`, so it
  serializes with engine graph execution.

An overlap implementation changes these lifetime guarantees. It must keep
each retired lane unavailable until its queued frames and in-flight decode
have drained or been invalidated, and it must fence callbacks before
`job.done` becomes visible. Cancellation is polled at talker-frame boundaries;
it cannot abort codec graph execution already in progress. A bounded-queue
wait must wake on cancellation, decode failure, and shutdown. Voice extraction
and every other codec-state operation must be serialized through the codec
worker. The batch-size-one path must use the same ownership/fencing rules or
explicitly remain synchronous.

## Acceptance criteria for the overlap prototype

- The talker can continue producing frames while the codec worker handles
  earlier frames, demonstrated by stage timelines rather than inferred from
  total time alone.
- The queue remains bounded and applies backpressure without audio loss.
- Audio callback order and format remain correct for normal completion,
  errors, cancellation, and more than one active lane.
- No audio for a cancelled turn is delivered after its cancellation
  acknowledgement; in-flight work limitations are documented accurately.
- Independent backend/thread settings work for both CPU and BLAS selections,
  with no concurrent use of shared mutable scheduler or backend state; any
  process-global BLAS thread limit is accounted for.
- The configured thread sum respects the server CPU budget by default and
  logs its actual affinity/cpuset constraints.
- Performance improvement is repeatable against the current streaming
  baseline, including first audio latency, RTF, CPU use, and peak RSS. If the
  measured gain does not justify the added engine and lifecycle complexity,
  keep the simpler synchronous path.

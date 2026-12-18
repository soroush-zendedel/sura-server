# Streaming parallelism implementation notes

This is an implementation log. Requirements and acceptance criteria are
authoritative in [streaming-parallelism-design.md](streaming-parallelism-design.md).
Product requirements remain authoritative in the [main README](../README.md).

## Current state

The engine has the synchronous streaming-width cap, separate talker and codec
backend pairs, and the initial bounded executor described below. The original
implementation decoded synchronously inside `tts_engine_codec_flush()` in
`third_party/qwentts.cpp/src/pipeline-tts.cpp`; current flushes submit owned
commands to the codec executor.

## Lifecycle findings

- `qt_synthesize()` waits for job retirement, keeping request parameters and
  callback data alive until completion.
- The batch worker owns `TtsEngine`; cancellation is polled at talker-frame
  boundaries. It does not interrupt an executing backend graph.
- Streaming callbacks run on the codec executor. Callback cancellation marks
  stable per-request state; the talker observes it at its next frame poll.
- Lane compaction waits for an executor fence before reusing codec stream
  state. The terminal fence also keeps callback state alive until retirement.
- `qt_free()` drains queued and active jobs before joining the batch worker.
  Voice extraction serializes with engine execution using `gpu_mu`.

## Implementation status

An initial bounded asynchronous codec executor is now implemented in
`pipeline-tts.cpp` and retained by `PipelineTTS` for the model lifetime. It owns each codec operation for streaming decode, stream
reset/restore/reference priming/snapshot/copy, reference encoding, and buffered
decode. Generated batch code is copied into an owned command; a long-running
decode can overlap subsequent talker work. Commands preserve the existing
cross-lane graph batch and callback order. Capacity is bounded by 8 frames per
maximum batch lane count.

Each slot has stable shared cancellation state captured by queued callbacks,
so callbacks do not retain pointers into movable slots. Completion fences run
before lane retirement/compaction; stream admission and buffered codec work
are serialized through the executor. Callback cancellation marks the shared
state, and the talker observes it at its next frame poll. Executor errors stop
new submissions and wake blocked callers; shutdown drains and joins the worker
before the codec pipeline is destroyed. The executor is retained by
`PipelineTTS`, so single-request synthesis does not create one thread per turn.
The engine divides the visible physical CPU budget across automatic talker and
codec worker counts; positive overrides may exceed the budget and are logged.

The first compile check succeeded:

```sh
cmake -S . -B /tmp/sura-stream-overlap-build -DCMAKE_BUILD_TYPE=Debug \
  -DSURA_ENABLE_BLAS=OFF
cmake --build /tmp/sura-stream-overlap-build --target qwen-tts --parallel 4
```

Real-model timeline overlap, queue saturation/backpressure, cancellation,
multi-lane retirement, ASan stress, CPU and BLAS builds, and seeded performance
comparisons are complete and recorded in
[streaming-parallelism-progress.md](streaming-parallelism-progress.md) and the
design. Queue high water, producer wait, command count, per-slot codec time,
process CPU utilization, and peak RSS are recorded. Fault injection for
decode/callback/shutdown errors, physical CPU ID reporting and cpuset/quota
runtime checks, and multi-request throughput remain open before production
acceptance.

## Source architecture analysis

### Ownership map

- `qwen.cpp` owns the public handle, the batch request queue, `gpu_mu`, and
  the long-lived batch worker. The worker currently owns a `TtsEngine` and
  calls `tts_engine_admit()` and `tts_engine_step()` while holding `gpu_mu`.
  The `max_batch <= 1` path instead constructs an engine inside
  `pipeline_tts_synthesize()` and runs it on the caller under the same mutex.
- `pipeline-tts.cpp` owns slot state, talker autoregressive decode and code
  prediction, staged stream codes, codec lane membership, callback dispatch,
  lane swap-removal, and final job status. This is the right boundary for
  publishing predicted frames, but it currently mixes producer and codec
  ownership in `tts_engine_codec_admit()` and `tts_engine_codec_flush()`.
- `pipeline-codec.cpp` owns persistent codec state: stream positions, causal
  convolution contexts, upsample/DAC carries, transformer KV rings, cached
  per-width/per-lane graphs and schedulers, reference snapshots, and lazy
  encoder state. `pipeline_codec_decode_stream_batch()` writes those mutable
  objects. It must have exactly one execution owner while overlap is enabled.
- `PipelineTTS` embeds `PipelineCodec`; `qt_context` owns separate talker and
  codec `BackendPair`s. Backend separation exists, but backend ownership alone
  does not serialize codec reset, prime, snapshot, copy, encode, decode, or
  free operations.

### Constraints derived from the source

1. The generated codes already live in `TtsSlot::all_codes`, but those vectors
   are diagnostic/buffered histories and are not safe queue storage. Slot
   objects are move-assigned during swap-removal. A work item must own a
   bounded copy of its codes and carry a stable request identity, lane
   generation, frame sequence, lane count, width, and callback/cancellation
   state that does not point into a movable slot.
2. The current cross-lane batching format is `[row][lane][codebook]` in the
   producer staging buffer and `[lane][codebook][time]` at graph upload. The
   worker must preserve this transpose and emit each lane's PCM in sequence.
   A lane with no real row uses zero codes but must receive no callback.
3. `codec_set` is a compact index, not a durable identity. `pipeline_codec_*`
   reset/restore/prime/copy operations mutate shared stream state and the LRU
   snapshots. Queue records therefore need a lane generation or immutable
   mapping, and lane membership changes must be ordered worker commands.
4. Current stream admit can reset a lane or restore a reference snapshot;
   a snapshot miss primes the staging set by repeatedly decoding reference
   codes, then snapshots and copies the result. Those operations must be
   serialized on the codec owner before generated frames for that lane.
5. Normal completion currently flushes a partial width before retiring a
   lane. The overlap version must enqueue an ordered terminal fence and wait
   for that lane's final callback before setting `job.done`. Lane compaction
   and `pipeline_codec_stream_copy_set()` must occur on the codec worker after
   all earlier work touching either source or destination set is complete.
6. Cancellation can be raised by either the `cancel` callback (talker poll)
   or `on_chunk` returning false (codec worker). Both paths need a stable
   atomic per-request state. A worker result already inside graph compute
   cannot be interrupted; mark it stale, suppress later callbacks, and resolve
   cancellation only after the in-flight task fence completes.
7. Decode errors are currently returned synchronously and mapped to
   `QT_STATUS_GENERATE_FAILED` for all active streaming slots. The worker must
   preserve the first diagnostic, wake blocked producers and waiters, and
   prevent subsequent queue items from invoking callbacks after failure.
8. `qt_free()` currently drains the public request queue and active slots,
   then frees `PipelineTTS` and both backends. Teardown must additionally stop
   admission to the codec queue, drain or cancel queued records according to
   the defined shutdown policy, join the codec worker, and only then free
   codec graphs, stream state, snapshots, weights, and backend handles.
9. `qt_extract_voice_ref()` serializes with the batch worker using `gpu_mu`,
   but `pipeline_codec_encode()` operates on the codec pipeline. The codec
   worker must own reference encode as a command too, or the public operation
   must wait for and reserve exclusive codec ownership. The same applies to
   synchronous `max_batch <= 1` synthesis and all error unwind paths.
10. Existing callbacks execute under the engine's serialized phase and the
    public API forbids re-entry. Keep callbacks on the codec worker in the
    prototype, with the PCM allocation valid through callback return. The
    server must use a bounded, promptly returning callback to avoid stalling
    all codec work.

### Implementation shape

Use a long-lived codec worker owned by `TtsEngine` (or by `qt_context` if it
must also serve voice extraction between syntheses). Define owned commands for
lane attach/prime, generated frame batches, lane retire/compact, codec encode,
barrier, and shutdown. One queue and one worker serialize every mutable
`PipelineCodec` operation. The producer queue capacity is charged in frames;
condition-variable waits are cancellation-aware and wake on completion,
failure, or stop. Keep the existing batched width ramp and multi-lane graph
execution by making one command carry a bounded aligned batch of lane rows.

Per-request shared state should outlive slot movement and contain a monotonic
request serial, lane generation, atomic cancel/terminal state, callback and
callback user data, first error, and completion fence. Queue records reference
that shared state rather than `TtsSlot *`. The producer may proceed with
talker decode while earlier codec commands run, but membership changes,
completion, job wakeup, pipeline teardown, and any competing codec operation
must await the relevant fence. Queue depth and producer wait time should be
instrumented in the engine logs.

Avoid holding `gpu_mu` across a codec wait if that prevents the worker or
voice extraction from making progress. The talker and codec use separate
backend pairs, but a GPU backend may still have device-wide constraints; retain
the mutex only where actual shared resources require it. CPU BLAS thread
controls may be process-global, so separate backend worker counts are not yet
proof of independent CPU scheduling.

### Files to change for implementation

- `third_party/qwentts.cpp/src/pipeline-tts.cpp`: stable request/lane state,
  bounded queue producer, asynchronous flush submission, fences before lane
  mutation and completion, and worker instrumentation.
- `third_party/qwentts.cpp/src/pipeline-tts.h`: internal worker lifecycle and
  cross-thread state declarations if kept outside the implementation unit.
- `third_party/qwentts.cpp/src/pipeline-codec.cpp` and `.h`: keep codec state
  APIs worker-confined; add only internal helpers needed for command execution
  or grouped state mutation.
- `third_party/qwentts.cpp/src/qwen.cpp`: coordinate worker start/stop,
  voice-reference encoding ownership, shutdown ordering, and public job wakeup.
- `docs/streaming-parallelism-design.md`, `README.md`, and
  `docs/interface-reference.md`: update only if user-visible settings or
  behavior changes; keep proposed internal controls out of server config until
  measured and accepted.

The ownership analysis above was completed before the initial executor was
implemented. The remaining limitations and verification gaps are listed in
Implementation status; do not treat the compile check as runtime validation.

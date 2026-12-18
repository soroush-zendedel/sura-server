# Streaming parallelism implementation progress

This document records implementation status and verification. The design and
acceptance criteria are authoritative in
[streaming-parallelism-design.md](streaming-parallelism-design.md); project
requirements are authoritative in the [main README](../README.md).

## Implemented

- [x] Added a bounded codec executor retained by `PipelineTTS` for the model
  lifetime. The queue capacity is charged in frames and sized to eight frames
  per configured batch lane.
- [x] Streaming flushes copy the selected code batch into an owned command and
  submit it to the executor. This allows talker work to continue while the
  codec processes an earlier batch. Existing chunk widths and cross-lane
  graph batching are retained.
- [x] Serialized codec stream reset, snapshot restore, reference priming and
  snapshot, lane state copy, reference audio encoding, and buffered decode
  through the executor.
- [x] Added stable shared cancellation state for queued callback records. The
  talker observes callback cancellation at its next frame poll. Queue waits
  poll cancellation, and lane retirement waits for queued codec work and
  callbacks to finish before state compaction and job completion.
- [x] Streaming callbacks now run on the codec executor thread for both
  single-sequence and batched synthesis. The PCM pointer remains valid only
  until the callback returns; callbacks must be thread safe, non-reentrant,
  and return promptly.
- [x] Executor failure prevents new submissions, wakes waiting producers, and
  causes the engine to fail active streaming work after a drain barrier.
  Pipeline teardown stops and joins the executor before freeing codec state.
- [x] Added queue command count, peak queued frames, producer wait time, and
  per-slot codec elapsed time logging.
- [x] When both thread counts are automatic, the engine splits the
  process-visible physical CPU budget between talker and codec workers.
  Positive counts override the split; the engine logs selected counts and
  warns when explicit counts exceed the detected budget.
- [x] Updated the native callback documentation, README, interface reference,
  optional controls note, design, and implementation analysis to describe the
  prototype and its current status.

## Build check

The CPU `qwen-tts` target compiled successfully with GNU C/C++ 13.3.0:

```sh
cmake -S . -B /tmp/sura-stream-overlap-build -DCMAKE_BUILD_TYPE=Debug \
  -DSURA_ENABLE_BLAS=OFF
cmake --build /tmp/sura-stream-overlap-build --target qwen-tts --parallel 4
```

- [x] Compile the CPU `qwen-tts` target.
- [x] Run `git diff --check` on the updated streaming documentation.
- [x] Rebuild the Release CPU and OpenBLAS `qwen-tts` targets after the
  scheduler ownership fix.
- [x] Run real-model benchmark repetitions for asynchronous and serialized
  codec paths; results are recorded below and in the design document.

## Runtime verification completed

- [x] Confirm talker and codec timeline spans overlap in the real-model run.
- [x] Saturate the 16-frame queue with a long real-model utterance and a slow
  callback. The queue reached 16 frames and the producer recorded 13.7 seconds
  waiting for capacity; the second lane still completed.
- [x] Exercise first audio, final partial flush, output ordering, two active
  lanes, lane reuse, and live WAV framing. The two-line CLI run emitted two RIFF
  headers in order; the concurrent C API run returned cancellation for one lane
  and success for the other.
- [x] Exercise cancellation while codec work is queued/running and while a
  producer waits for queue capacity. The canceled lane returned `QT_STATUS_CANCELLED`
  and did not prevent the other lane completing 32 callback chunks.
- [x] Run AddressSanitizer on a long two-lane slow-callback stress case. It
  completed without a sanitizer report after graph schedulers were isolated.
- [x] Build CPU and OpenBLAS Release configurations. A real-model OpenBLAS
  smoke run completed; BLAS did not improve the prior CPU comparison.
- [x] Measure first audio, RTF, process CPU time/utilization, peak RSS, and queue
  metrics for three async and three serialized runs. Details are in the design
  document.

## Focused verification commands

Release rebuilds after the scheduler fix:

```sh
cmake --build /tmp/sura-stream-overlap-release --target qwen-tts --parallel 4
cmake --build /tmp/sura-stream-overlap-blas --target qwen-tts --parallel 4
```

Seeded async and serialized comparison (paths are local licensed model assets;
the benchmark itself writes artifacts under `/tmp`):

```sh
python3 tools/streaming-benchmark.py --cli /tmp/sura-stream-overlap-release/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --text 'Hello there.' \
  --threads 3 --codec-threads 3 --repetitions 3 --stream-frames 8 \
  --output-dir /tmp/sura-overlap-postfix-async
```

The serialized comparison used the same command plus `--synchronous-codec` and
`--output-dir /tmp/sura-overlap-postfix-sync`. All six runs exited zero and
produced valid RIFF/WAVE output. Async median RTF was 1.693 versus 2.206
serialized; median first-audio startup was 1.673 versus 1.622 seconds. Peak RSS
was approximately 2.63 GiB in both. `git diff --check` passes.

## Comparison with Python Sura

The Python project virtual environment used Python 3.12.3 and
`qwentts_cpp_cpu==0.4.2` (native qwentts revision `4d80a09`). The C++ prototype
was revision `87c95f4`. Both used the same local Base Q4_K_M talker, Q4_K_M
codec, licensed neutral WAV, text `Hello there.`, seed 41, 3 talker threads,
3 codec threads, and stream width 4. The Python binding does not support width
8. Each measurement was a fresh process and included model and voice setup in
wall time. Neither run pinned CPU affinity.

| Path | Native RTF (3 runs) | Median | Startup-inclusive first audio | Process CPU average | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: |
| Python Sura + native 0.4.2 | 1.623, 1.625, 1.609 | 1.623 | 4.35–4.37 s | 292% (2.92 logical CPUs) | 3.06 GiB |
| C++ overlap prototype | 1.655, 1.673, 1.724 | 1.673 | 1.61–1.64 s | 256% (2.56 logical CPUs) | 2.63 GiB |
| C++ serialized executor | 2.273, 2.201, 2.147 | 2.201 | 1.60–1.63 s | 220% (2.20 logical CPUs) | 2.63 GiB |

The host exposes 6 physical cores and 12 logical CPUs (SMT enabled), with
cpuset `0-11`; each implementation was configured for 3+3 worker threads.
The process CPU percentages above are CPU-seconds divided by wall-seconds;
100% equals one fully used logical CPU. As a fraction of all 12 logical CPUs,
the averages are about 24% for Python, 21% for C++ overlap, and 18% for the
serialized path. A system monitor that normalizes across the whole machine can
therefore stay well below 100% while process CPU exceeds 100% by the per-core
convention.

This is directional, not a clean winner comparison. The native revisions
differ, and the Python runtime generated 0.72 seconds (9 frames) while the C++
runtime generated 0.64 seconds (8 frames) from the same seed. The Python
native RTF was about 3% lower than C++ overlap, close enough that this short
run does not establish a meaningful regression or improvement. Startup timing
also differs substantially between the installed Python binding and the
standalone CLI, while both include model and voice setup. The earlier async vs
serialized C++ comparison shows a clearer overlap benefit within one binary;
these results do not prove that the Python wrapper itself improves inference.

### Higher CPU thread counts

The same comparison was repeated with **6 talker + 6 codec threads** on the
same host (6 physical cores, 12 logical CPUs), still at width 4. Three runs
per path completed successfully:

| Path | Native RTF values | Median RTF | Process CPU average | Startup-inclusive first audio | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: |
| Python Sura + native 0.4.2 | 1.386, 1.314, 1.369 | 1.369 | 544% (5.44 logical CPUs) | 3.71–3.79 s | 3.06 GiB |
| C++ overlap prototype | 1.356, 1.390, 1.362 | 1.362 | 445% (4.45 logical CPUs) | 1.53–1.55 s | 2.63 GiB |
| C++ serialized executor | 1.663, 1.588, 1.645 | 1.645 | 363% (3.63 logical CPUs) | 1.46–1.51 s | 2.63 GiB |

Compared with each path's earlier 3+3 run, median native RTF improved about
16% for Python and 19% for C++ overlap. At 6+6, Python and C++ overlap RTFs
were effectively tied for this short utterance; C++ used fewer average CPU
threads over the full process interval and had lower peak RSS, but startup
costs and native revision differ. The C++ overlap path was about 17% faster
than its own serialized path by median RTF. These are averages across the full
process, not peak CPU usage during inference, and 6+6 requests 12 worker
threads on a six-physical-core CPU.

WAVs are saved under `/tmp/sura-python-6t-run-{1,2,3}.wav`,
`/tmp/sura-overlap-width4-6t-async/`, and
`/tmp/sura-overlap-width4-6t-sync/`. The underlying native Python logs are
`/tmp/sura-python-6t-run-{1,2,3}.log`.

## OpenBLAS comparison

The OpenBLAS-enabled Release binary was verified with `ldd` to load both
`libggml-blas.so.1` and `libopenblas.so.0`. Runtime logs confirmed that both
talker and codec selected the BLAS backend. The test used the same text, seed,
model pair, reference WAV, width 4, and 6+6 worker setting as the CPU run:

| OpenBLAS setting | RTF values | Median RTF | Process CPU average | First audio | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: |
| `OPENBLAS_NUM_THREADS=6` | 2.314, 2.265, 2.551 | 2.314 | 690–710% | 1.79–1.95 s | 2.64 GiB |
| `OPENBLAS_NUM_THREADS=1` | 2.217, 2.205, 2.345 | 2.217 | 644–673% | 1.68–1.85 s | 2.64 GiB |
| CPU backend overlap, same 6+6 setting | 1.356, 1.390, 1.362 | 1.362 | 436–446% | 1.53–1.55 s | 2.63 GiB |

On this host and short utterance, OpenBLAS was substantially slower and used
more CPU than the CPU backend; setting its internal thread count to one helped
slightly but did not change that result. The sample does not support selecting
BLAS as a performance optimization for this workload. WAVs are in
`/tmp/sura-overlap-width4-6t-blas/` and
`/tmp/sura-overlap-width4-6t-blas-1thread/`.

### Longer listening comparison

To compare sound over a longer sample, one run per backend used the exact same
seeded text, 6+6 worker setting, width 4, models, and reference WAV. The CPU
backend used async overlap; the BLAS run used `OPENBLAS_NUM_THREADS=1`.

> At the edge of the old garden, a narrow stone path disappeared beneath the
> trees. Mara walked slowly, listening to the leaves move above her and the
> quiet water running nearby. She had come here many times, but tonight the
> familiar place seemed different. A small lantern glowed beside the wooden
> bridge, its warm light reflected in the stream. She paused, took a deep
> breath, and remembered the promise she had made to return before morning.
> Then she followed the path toward the far gate, carrying the peaceful sound
> of the garden with her.

| Backend | Audio length | First audio | Wall time | RTF | Process CPU average |
| --- | ---: | ---: | ---: | ---: | ---: |
| CPU overlap | 30.00 s | 1.81 s | 36.89 s | 1.182 | 1094% |
| BLAS overlap, one OpenBLAS thread | 29.92 s | 2.78 s | 60.16 s | 1.961 | 1116% |

Both outputs completed with valid WAV framing. The CPU backend reached the
first audio sooner and generated the longer sample faster. The two outputs
are available at `/tmp/sura-longtext-cpu-overlap/stream-4-run-1.wav` and
`/tmp/sura-longtext-blas/stream-4-run-1.wav`. These are one-run listening
samples, not a multi-run performance estimate.

**User-reported listening assessment:** the BLAS overlap WAV had amazingly
better speech naturalness and beauty than the CPU overlap WAV. This is
subjective listening feedback from the user; it is separate from the measured
RTF and CPU results above.

## Remaining before production acceptance

- [ ] Add deterministic fault injection for codec graph failure, callback
  failure, and executor shutdown with queued work; verify first-error
  propagation and waiter wakeup. These paths are not reliably triggerable with
  normal model inputs, so current runtime checks do not claim coverage.
- [ ] Report the actual allowed physical CPU IDs/topology and validate behavior
  under an explicit cpuset and CPU quota. Current detection budgets worker
  counts from physical-core count and quota, but does not log the CPU ID set or
  pin either pool.
- [ ] Measure initialization cost and multi-request throughput under the
  documented concurrency policy. Current benchmark is single utterance and
  measures process startup together with first audio.
- [ ] Repeat benchmark on additional texts and hardware. The measured short
  utterance result is directional, not a release performance guarantee.

## CLI backend policy

The standalone `qwen-tts` CLI accepts `--backend cpu|blas|mkl|blis`. If the
option and a non-empty legacy `GGML_BACKEND` override are both absent, buffered WAV
output selects BLAS when available (CPU otherwise), while callback streaming
to `-o -` selects CPU. `--backend` overrides `GGML_BACKEND`; the selected
environment value is scoped to native model initialization and then restored.
Codec/talker overlap applies to streamed callback output. Buffered batch output
uses the buffered decode path and does not overlap those stages.

Verified after rebuilding both CPU and OpenBLAS Release CLIs:

- Buffered output with no backend override logged `backend=BLAS` and completed
  a valid 0.72-second WAV.
- Callback streaming with no backend override logged `backend=CPU`, showed
  overlapping codec/talker timeline spans, and completed a valid WAV.
- Callback streaming with `--backend blas` logged BLAS for both talker and
  codec and completed successfully.
- `git diff --check` passes.

## Intel oneMKL runtime check

The host has Intel oneMKL 2026.3 installed. After sourcing
`/opt/intel/oneapi/setvars.sh`, the clean Release build at
`/tmp/sura-server-onemkl` linked `libmkl_intel_lp64`, `libmkl_intel_thread`,
`libmkl_core`, and `libiomp5`; `ldd` resolved all of them. The CLI logged
`backend=BLAS vendor=MKL` for `--backend mkl`, and a short seeded streaming
smoke completed. An OpenBLAS build rejected `--backend mkl` with exit code 1,
as intended.

The initial MKL build generated clipped, noise-like audio at six MKL threads.
Stage-isolation runs showed that a one-thread MKL sample had speech-like
waveform statistics. Inspection found the backend changing MKL's process-wide
thread count on every matrix operation, even though talker and codec work can
overlap. The BLAS backend now uses `mkl_set_num_threads_local(1)` for MKL
`MUL_MAT` and `OUT_PROD`, preventing cross-worker thread-setting changes and
avoiding the distorted multithreaded result. The configured thread counts
continue to apply to CPU fallback work.

After rebuilding, the same 83-word sample was run with seed 41, the same model
pair and reference WAV, six talker and six codec workers, and stream width 4.
It completed normally and produced `/tmp/sura-longtext-onemkl-fixed.wav`:

| Backend | Audio length | First audio | Engine time | RTF | RMS level | Rough frequency |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU overlap | 30.00 s | 1.81 s | 36.89 s | 1.182 | -17.1 dBFS | 342 Hz |
| OpenBLAS overlap, one OpenBLAS thread | 29.92 s | 2.78 s | 60.16 s | 1.961 | -17.4 dBFS | 390 Hz |
| oneMKL overlap, one MKL thread per SGEMM | 29.12 s | 1.63 s | 36.18 s | 1.243 | -16.7 dBFS | 341 Hz |

The oneMKL duration, RMS level, and rough-frequency measurement are close to
the CPU output. This supports that the corrected file is no longer noise-like;
the user should still judge naturalness by listening. The earlier files
`/tmp/sura-longtext-onemkl.wav` and `/tmp/sura-longtext-onemkl-codec1.wav`
were generated before the fix and should not be used as quality samples.

Current reproducible checks:

```sh
. /opt/intel/oneapi/setvars.sh
pkg-config --modversion mkl-sdl  # 2026.3
ldd /tmp/sura-server-onemkl/qwen-tts | rg 'mkl|iomp|not found'
```

Build and selector verification pass. Long-text correctness and buffered WAV
verification remain open; see the [oneMKL plan](onemkl-backend-plan.md).

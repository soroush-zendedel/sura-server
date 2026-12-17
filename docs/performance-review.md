# qwentts.cpp and ggml performance review

This is a source review of the vendored CPU inference path, with measured
results from the local 0.6B Base workload where available. It identifies
experiments to run before changing kernels or upstream code. Product
requirements and acceptance criteria remain in the project
[`README.md`](../README.md); the broader engine inventory is in
[`qwentts-capabilities.md`](qwentts-capabilities.md), and resource behavior is
in [`native-resource-audit.md`](native-resource-audit.md).

## What the measurements say

The local controlled run generated the same 59 frames (4.72 seconds of audio)
with six and twelve worker threads. Six workers completed in 6.204 seconds
(RTF 1.314); twelve took 6.916 seconds (RTF 1.465). The twelve-worker run used
more CPU but was about 11.5% slower. More workers are therefore not the next
optimization for this host and model.

In the six-worker report, codec decode was about 2.95 seconds of 6.20 seconds
of engine time, compared with about 2.02 seconds for the code predictor and
1.13 seconds for talker decode. That run wrote a WAV file without an audio
callback, so it measured the **buffered** codec path. Its codec time is not a
measurement of the server's future streaming path. Codec is the first stage to
profile at finer granularity. These wall-clock stage totals can include graph
construction, allocation, packing, scheduling, and readback around graph
execution; they do not prove that a particular ggml operator or kernel is the
cause.

## Codec paths in this source

### Buffered decode used by the measured WAV-file CLI runs

With no `on_chunk` callback, synthesis collects all generated codes and then
calls `codec_chunked_decode()`. The default `codec_chunk_sec=24` converts to a
large chunk of roughly 300 frames, so a short output such as 59 frames normally
goes through one codec graph. For every chunk, this path:

1. Copies the selected code range into a chunk-local vector.
2. Builds the quantizer, convolution, transformer, upsample, and DAC graph.
3. Resets and allocates through the backend scheduler, uploads codes,
   positions, and the attention mask, and computes the graph.
4. Copies decoded samples back to a host vector, then appends them to the full
   output vector.

The graph uses 16 codebooks to create a 512-wide latent sequence, followed by
causal convolution, a sliding-window transformer, upsampling, and a four-block
DAC decoder. Each DAC block has three residual units. The DAC repeatedly
applies convolutions and Snake activations while upsampling to 24 kHz. This
large graph is a plausible source of CPU work, but source shape alone cannot
establish which operation dominates.

The most concrete buffered-path overhead candidate is rebuilding the graph and
recreating chunk vectors on each decode. It may be avoidable through carefully
bounded graph reuse, but request lengths vary, and caching many shapes can
increase memory. Benchmark graph construction/allocation separately from
`ggml_backend_sched_graph_compute()` before implementing a cache. For long
outputs that span multiple chunks, also measure repeated left-context decode:
those context frames are intentionally recomputed for continuity.

### Streaming decode intended for the server

With an `on_chunk` callback, the engine uses a stateful stream graph instead.
It builds graph shapes lazily for chunk widths 1, 2, 4, and 8 (and batch lane
counts), then reuses those graphs. Each flush packs pending codes from
time-major to codebook-major layout, prepares positions/KV rows/attention
mask, uploads inputs, computes, copies audio to host, and invokes callbacks.
The fixed width ramp grows 1→2→4→8 to deliver an early first chunk and then
amortize overhead. Changing widths trades first-audio latency and callback
frequency against throughput.

In this path the `codec_ms` timer wraps the whole flush, including host packing
and callback execution, and the same batched wall time is charged to each
active lane. It must not be interpreted as per-request isolated graph time.
Profile warmed steady-state shapes separately from first-use graph creation,
and use a nonblocking callback when measuring inference. A slow callback
directly lengthens this stage.

### What a useful next profile must separate

For buffered and streaming modes, record separate wall times for graph build,
scheduler allocation, input packing/upload, graph compute, audio readback, and
callback delivery. In the graph, inspect per-operation timing for quantizer
projection, transformer attention, upsampling, DAC transposed convolutions,
and residual convolutions. Compare the same output length and same CPU worker
count, and run enough repetitions to distinguish warm-up and scheduling noise.

Linux `perf` profiling was attempted but could not run: the installed launcher
has no matching `perf` executable for the active kernel, and the host setting
`perf_event_paranoid=4` restricts sampling. A later temporary ggml graph-node
timer was used to rank operator types; it is not a sampled function profile
and does not expose per-thread kernel CPU time.

## Temporary codec timing run

To get useful timings despite `perf` being unavailable, temporary diagnostic
timers were added locally around codec stages and ggml CPU graph nodes. The
instrumented sources were rebuilt into `/tmp/sura-qwen-pinned-build`; all
temporary source instrumentation was then removed. The source tree has no
remaining qwentts.cpp or ggml profiling edits.

Both runs used the local six-thread CPU build, the same 0.6B Base GGUF pair,
licensed neutral reference, fixed input text, and seed 42. Each generated 67
frames / 5.36 seconds of valid 24 kHz mono WAV audio.

| Path | Codec compute | Other codec stages | Whole engine / RTF | Peak RSS |
|---|---:|---:|---:|---:|
| Buffered WAV | 3,367–3,376 ms | graph build 0.34–0.35 ms; scheduler allocation 0.46–0.47 ms; input setup/upload 0.01 ms; audio readback 0.21–0.22 ms | 7,062–7,072 ms / 1.318–1.319 | 3,062,260 KiB |
| Streaming WAV to `/dev/null` | 3,261 ms summed over 1/2/4/8-frame flushes | each 1/2/4/8-frame graph built once in 0.66–0.92 ms; input prep/upload, audio readback, packing, and callback each below 0.01–0.05 ms displayed precision | 7,027 ms / 1.311 | 2,786,204 KiB |

The streaming callback measurement used a local WAV writer directed to
`/dev/null`; it is not a network or WebSocket timing. Both modes show that
codec compute dominates and host-side packing/readback is tiny for this
single-lane sample. The buffered and streaming compute totals are close for
the same number of frames.

The temporary per-node graph instrumentation reported the buffered codec
graph's critical-path wall time by ggml operation type:

| ggml operation | Node count | Summed node/barrier wall time |
|---|---:|---:|
| `MUL_MAT` | 115 | about 2,391 ms |
| `IM2COL` | 29 | about 468 ms |
| `COL2IM_1D` | 6 | about 114 ms |

Other operations together account for the remainder. These values measure
node execution spans including inter-thread synchronization; they are not
per-thread CPU time and can include barrier waiting. They are useful for
ranking graph work, not for judging an individual CPU kernel's efficiency.
The profiling instrumentation adds timing calls at graph nodes, so treat the
numbers as approximate.

The largest individual `MUL_MAT` nodes correspond to high-rate DAC residual
convolutions. For example, nodes with output shape `[128640, 96]` use a
`[672, 128640]` im2col matrix and `[672, 96]` weights: the 672 reduction
dimension is 7 taps × 96 channels. Three such nodes each took about 109–111
ms. Nodes at the preceding 192- and 384-channel stages took roughly 136–164
ms apiece. This ties the dominant work to the decoder's repeated 7-tap
convolutions over long upsampled sequences. The graph already lowers these
convolutions to im2col plus matrix multiplication.

The measurements identify the long-sequence causal convolutions as an
optimization target, but they do not prove that a fused direct convolution
would be faster. The dominant cost is the matrix multiplication after ggml has
lowered convolution to im2col; replacing it with a direct kernel would trade an
optimized GEMM for a new convolution implementation. A direct kernel could
avoid patch materialization, but may lose more in arithmetic throughput than
it saves in memory traffic.

The focused direct-convolution prototype and its result are recorded below.
It produced no repeatable speedup. The pinned BLAS source has since been
restored, and the direct graph paths now use the same BLAS-first, CPU-fallback
scheduler as the rest of the engine.

The streaming per-node sample showed the same operation families: an 8-frame
flush spent about 291–296 ms in `MUL_MAT`, 41–42 ms in `IM2COL`, and 10–12 ms
in `COL2IM_1D`, out of about 378–387 ms total graph compute. Thus the same DAC
convolution work dominates both paths; changing the streaming width ramp is
unlikely to remove the primary compute cost.

## Direct-convolution prototype result

A temporary fused F32 causal-convolution operator was prototyped for the DAC's
square 7-tap residual convolutions at 96, 192, 384, 768, and 1536 channels. It
replaced each matching im2col-plus-matmul sequence with a parallel direct
kernel and folded the bias into that operator. The same prototype was used in
buffered and streaming graph construction. It was opt-in through a temporary
environment switch and was removed after the comparison.

The PCM output matched the original ggml path **bit for bit** for both
buffered output and streaming output. Runtime results did not show a reliable
gain:

| Mode | Original codec time | Direct prototype codec time | Observation |
|---|---:|---:|---|
| Buffered, two uninstrumented runs | 3,359 / 3,377 ms | 3,348 / 3,376 ms | About 0.2% lower average, within run variation |
| Streaming | 3,270 ms uninstrumented | 3,282 ms with target-node profiling | Not directly comparable; profiling overhead prevents a timing conclusion |

Temporary node timing measured the 12 targeted convolutions at 1,684.43 ms
with the original path and 1,684.31 ms with the direct path. This graph-node
metric includes thread-barrier waiting, but it confirms that the prototype did
not reduce the measured critical path. In the corresponding instrumented
buffered runs, codec time was 3,351 ms original and 3,408 ms direct, while
whole engine time was 7,027 ms original and 7,073 ms direct. The profiled
streaming run is likewise diagnostic only because its original and direct
timings were not collected with identical instrumentation.

**Conclusion:** do not keep or promote this direct kernel. It is numerically
correct but does not outperform ggml's existing convolution lowering on this
six-core host. This prototype tested a straightforward direct loop; a better
SIMD or cache-blocked convolution could behave differently, but requires a
stronger design and a focused kernel benchmark before another full synthesis
trial.

## OpenBLAS comparison

The host is an Intel Core i5-10500T (6 physical cores, 12 logical CPUs), GCC
13.3.0, OpenBLAS 0.3.26, and the pinned ggml commit recorded in
[`third_party/qwentts.cpp/ggml/README.md`](../third_party/qwentts.cpp/ggml/README.md).
The matching BLAS backend source and registration header were restored from
commit `c044c6f03892f9d5e98213b05f8afea1f8b0d3c9`.

The initial crash came from the engine directly sending its talker decode,
code predictor, and streaming codec graphs to the selected backend. BLAS
supports only a subset of ggml operations, so it aborted on `GET_ROWS`. Those
graphs now allocate and compute through the existing BLAS-first, CPU-last
scheduler. Supported matrix operations can run on BLAS; unsupported operations
fall back to CPU. BLAS is enabled in the ordinary project build. These
controlled comparisons explicitly configure one BLAS-off CPU build and one
BLAS-on OpenBLAS build. Backend selection now checks the device type before
enabling GPU-only paths, and its thread setter receives the requested worker
count.

Configure the two builds in separate temporary directories:

```sh
cmake -S third_party/qwentts.cpp -B /tmp/sura-qwen-cpu-sched \
  -DCMAKE_BUILD_TYPE=Release -DSURA_ENABLE_BLAS=OFF \
  -DGGML_NATIVE=OFF -DGGML_OPENMP=ON -DGGML_AVX2=ON \
  -DGGML_BUILD_TESTS=OFF -DGGML_BUILD_EXAMPLES=OFF
cmake --build /tmp/sura-qwen-cpu-sched --target qwen-tts --parallel 6

cmake -S third_party/qwentts.cpp -B /tmp/sura-qwen-openblas-sched \
  -DCMAKE_BUILD_TYPE=Release -DSURA_ENABLE_BLAS=ON \
  -DGGML_BLAS_VENDOR=OpenBLAS -DGGML_NATIVE=OFF \
  -DGGML_OPENMP=ON -DGGML_AVX2=ON \
  -DGGML_BUILD_TESTS=OFF -DGGML_BUILD_EXAMPLES=OFF
cmake --build /tmp/sura-qwen-openblas-sched --target qwen-tts --parallel 6
```

Use the same model, reference WAV, text, six threads, greedy sampling, and
frame cap for both runs. Set `GGML_BACKEND=BLAS` only for the BLAS executable.
The local check used the Base 0.6B Q4_K_M model, `personas/default/neutral.wav`,
the fixed sentence below, and `--max-new 67`. Each backend was run twice, in
alternating order. All four outputs were valid 24 kHz mono PCM WAV files with
67 frames and 128,640 samples. Repeats were byte-identical within each
backend; CPU and OpenBLAS WAV hashes differed, so this check confirms valid,
repeatable synthesis but not bit-identical audio across math libraries.

The exact run shape was:

```sh
printf '%s\n' 'Hello, this is a fixed codec profiling sentence for measuring generated speech.' |
  env LD_LIBRARY_PATH=/tmp/sura-qwen-cpu-sched /usr/bin/time -f 'ELAPSED_SECONDS=%e MAX_RSS_KB=%M' \
  /tmp/sura-qwen-cpu-sched/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --threads 6 --greedy --max-new 67 \
  -o /tmp/sura-cpu-greedy.wav

printf '%s\n' 'Hello, this is a fixed codec profiling sentence for measuring generated speech.' |
  env GGML_BACKEND=BLAS LD_LIBRARY_PATH=/tmp/sura-qwen-openblas-sched \
  /usr/bin/time -f 'ELAPSED_SECONDS=%e MAX_RSS_KB=%M' \
  /tmp/sura-qwen-openblas-sched/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --threads 6 --greedy --max-new 67 \
  -o /tmp/sura-openblas-greedy.wav
```

| Engine time | CPU run 1 | CPU run 2 | OpenBLAS run 1 | OpenBLAS run 2 |
|---|---:|---:|---:|---:|
| First frame codes | 152.5 ms | 146.7 ms | 178.7 ms | 182.4 ms |
| Talker decode | 1,476.5 ms | 1,441.8 ms | 1,348.7 ms | 1,301.5 ms |
| Code predictor | 2,970.0 ms | 2,917.9 ms | 2,539.3 ms | 2,494.4 ms |
| Codec decode | 3,358.2 ms | 3,384.5 ms | 3,568.5 ms | 3,605.4 ms |
| Whole engine | 7,910.8 ms | 7,849.7 ms | 7,596.8 ms | 7,547.1 ms |
| RTF | 1.476 | 1.464 | 1.417 | 1.408 |

Across these two greedy runs, OpenBLAS averaged about 3.9% lower whole-engine
time, with about 9% lower talker decode and 14.5% lower code-predictor time.
Codec decode averaged about 6.4% slower, so BLAS is not a general codec
convolution speedup. These are only two local runs; more repetitions and CPU
affinity control are needed before treating the small total gain as stable.
First frame codes were about 31 ms slower with OpenBLAS, and peak RSS was about
60 MiB higher. The oneMKL development package was
not installed on this host, so there is no oneMKL result yet. To compare it,
install oneMKL development files, source the oneAPI environment, and configure
a separate build with `SURA_ENABLE_BLAS=ON` and
`-DGGML_BLAS_VENDOR=Intel10_64lp`. This is ggml/CMake's LP64 threaded MKL
vendor setting; this checkout also looks for the `mkl-sdl` pkg-config module
to locate MKL headers when CMake does not report them.

The matched benchmark text was:

```text
Hello, this is a fixed codec profiling sentence for measuring generated speech.
```

The engine's log label `TTFA` is inaccurate for buffered synthesis: the timer
stops when the first acoustic code frame is ready, before the codec returns
audio. The existing values around 128–148 ms are **time to first frame codes**.
For actual time to first audio, measure at the first audio callback. This is
especially important when comparing a future streaming server with buffered
CLI runs.

## BLAS thread scaling: 3, 6, and 12 threads

On 2026-12-17, the OpenBLAS-enabled root build was run on the Intel Core
i5-10500T (6 physical cores, 12 logical CPUs). The 3-thread, 6-thread, and
12-thread tests used the same Base 0.6B Q4_K_M talker and codec,
`personas/default/neutral.wav`, fixed text,
greedy decoding, and a 64-frame cap. The 3-thread run was pinned to CPUs 0-2;
the 6-thread run to CPUs 0-5, one logical CPU per physical core; and the
12-thread run to CPUs 0-11, including SMT siblings. The engine log confirmed
the BLAS backend and requested worker count in each run. Each setting was
repeated twice; runs were sequential.

The 64-frame cap was used so all six runs did equal work. An earlier 67-frame
cap let greedy EOS stop the 12-thread runs one frame earlier, so those runs are
not included in this matched comparison. All six matched outputs were valid
24 kHz mono 16-bit PCM WAVs, each 5.12 seconds long. Repeated outputs were
byte-identical within each setting; the WAV hashes differed between thread
counts.

| Measure (mean of 2) | 3 threads, 3 cores | 6 threads, 6 cores | 12 threads, 12 logical CPUs |
| --- | ---: | ---: | ---: |
| First frame codes | 284.4 ms | 142.6 ms | 168.1 ms |
| Talker decode | 1,487.5 ms | 1,178.3 ms | 1,450.8 ms |
| Code predictor | 2,778.7 ms | 2,303.2 ms | 2,838.2 ms |
| Codec decode | 6,225.0 ms | 5,419.7 ms | 8,066.0 ms |
| Whole engine | 10,733.4 ms | 9,005.3 ms | 12,481.2 ms |
| RTF | 2.096 | 1.759 | 2.438 |
| Process elapsed | 12.99 s | 12.31 s | 17.27 s |
| Peak RSS | 3,101,306 KiB | 3,104,048 KiB | 3,107,856 KiB |

For this host, model, and BLAS backend, raising the worker count from six
physical cores to twelve logical CPUs made generation slower. Three cores
were also slower than six, but faster than twelve. Six cores were fastest for
this workload; three cores had nearly twice the first-frame-code latency of
six. At twelve threads, codec decode accounted for most of the regression.
Peak memory was effectively unchanged across all three settings.

Reproduce each setting from the project root using the default BLAS build at
`/tmp/sura-server-default-blas`:

```sh
printf '%s\n' 'Hello, this is a fixed codec profiling sentence for measuring generated speech.' |
  env GGML_BACKEND=BLAS LD_LIBRARY_PATH=/tmp/sura-server-default-blas \
  /usr/bin/time -f 'ELAPSED_SECONDS=%e MAX_RSS_KB=%M' \
  taskset -c 0-5 /tmp/sura-server-default-blas/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --threads 6 --greedy --max-new 64 \
  -o /tmp/sura-blas-6x64.wav

printf '%s\n' 'Hello, this is a fixed codec profiling sentence for measuring generated speech.' |
  env GGML_BACKEND=BLAS LD_LIBRARY_PATH=/tmp/sura-server-default-blas \
  /usr/bin/time -f 'ELAPSED_SECONDS=%e MAX_RSS_KB=%M' \
  taskset -c 0-2 /tmp/sura-server-default-blas/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --threads 3 --greedy --max-new 64 \
  -o /tmp/sura-blas-3x64.wav

printf '%s\n' 'Hello, this is a fixed codec profiling sentence for measuring generated speech.' |
  env GGML_BACKEND=BLAS LD_LIBRARY_PATH=/tmp/sura-server-default-blas \
  /usr/bin/time -f 'ELAPSED_SECONDS=%e MAX_RSS_KB=%M' \
  taskset -c 0-11 /tmp/sura-server-default-blas/qwen-tts \
  --model models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --ref-wav personas/default/neutral.wav --threads 12 --greedy --max-new 64 \
  -o /tmp/sura-blas-12x64.wav
```

## Ranked improvement opportunities

### 1. Profile codec decode inside the stage

Instrument codec input packing, graph compute, output conversion/copy, and
callback delivery separately. The current aggregate codec timer combines
multiple operations. Run repeated trials with fixed model, reference, text,
seed, worker count, CPU affinity, and build; report median and spread. This
will show whether effort belongs in ggml operators, layout conversion, or
streaming callback work.

The codec has both buffered chunked decode and streaming batched decode paths.
The streaming path prepares positions and row buffers, packs frame codes,
then invokes prebuilt graph shapes for widths 1, 2, 4, and 8. This gives
concrete things to measure, but changing the fixed 1→2→4→8 ramp also changes
first-audio latency and callback cadence. Treat ramp tuning as a latency vs.
throughput experiment, not an unconditional speed improvement.

### 2. Compare CPU build variants on the deployment class

The vendored ggml CMake exposes native CPU optimization, AVX family feature
selection, CPU repacking, OpenMP, and link-time optimization. The prior local
build was configured with `GGML_NATIVE=OFF`; a host-specific build with native
features enabled may improve kernel speed, but it can reduce portability to
older/different CPUs. LTO is also a build experiment rather than a guaranteed
win. Compare variants on the same host and workload, verify detected compile
features, and retain a portable build for deployment targets that differ.

The CPU backend already contains architecture-specific vectorized kernels,
quantized matrix multiplication/repacking, and CPU feature selection. That
makes “add another faster compute module” premature: first identify an operator
that dominates the measured graph, confirm its current dispatch path, and
compare a targeted kernel against the existing one. An alternate backend or
GPU path would also violate this project's CPU-only scope.

### 3. Reduce per-frame host allocation and duplication

`pipeline_tts_synthesize()` currently constructs a new `std::vector<int32_t>`
for each generated frame, copies it into `all_codes`, reads it again into
`prev_ids`, and in streaming mode copies the last frame into the codec pending
buffer. It also reserves `all_codes` from `max_new_tokens` for each request.
For streaming requests, retaining every frame in `all_codes` appears
unnecessary outside debug dump paths: the frame could be copied directly into
the pending codec row and `prev_ids`, while tracking the frame count separately.
Buffered mode still needs codes for its final decode.

This is a small, reviewable optimization candidate, but it is unlikely to
explain multi-second codec time by itself. Any change must preserve debug
dumps, completion frame counts, EOS behavior, and buffered output. Measure
host time and allocation counts before and after.

### 4. Reuse scratch vectors in the autoregressive loop

Talker and predictor steps create temporary vectors for IDs, overlays, logits,
and intermediate codes. Some are local to each step and may repeatedly
allocate if their capacities are not reused. Profile allocator activity and
host-side time first; then move suitable scratch storage into per-slot reusable
buffers. Keep buffers per slot to avoid races when batch mode is active.

### 5. Tune CPU thread count, placement, and batch independently

Keep the physical-core worker default as the starting point. The six-versus-
twelve result shows that SMT workers can reduce performance in this workload.
Benchmark a small range around the physical-core count, with repeated runs and
the same CPU placement. A quota limits available CPU time but does not bind
threads to physical cores; deployment affinity remains relevant.

Increasing `max_batch` targets aggregate throughput across concurrent turns,
not necessarily single-request latency. It also increases KV and codec state
memory and changes scheduling. Benchmark it only after the server's admission
and bounded-queue behavior exists, recording per-turn latency, throughput,
peak RSS, and tail latency.

## Suggested order

1. Establish repeatable baseline runs and collect stage-level codec timings.
2. Compare native CPU build features and LTO without changing inference code.
3. If graph compute dominates, profile the hottest ggml operators and inspect
   their dispatched CPU kernels before proposing a specialized implementation.
4. If host work or allocations matter, optimize per-frame retention and
   scratch-buffer reuse as separate changes.
5. Evaluate streaming ramp and batch settings against both first-audio latency
   and sustained throughput.

For every comparison, preserve output validity and measure true first audio at
the callback. Do not compare a buffered engine's first-code timestamp with a
streaming server's first-audio timestamp.

## Evidence and limits

- Source inspected: `third_party/qwentts.cpp/src/pipeline-tts.cpp`,
  `src/pipeline-codec.cpp`, `src/pipeline-codec.h`, and vendored ggml CPU
  CMake/kernel sources.
- Existing same-workload six-versus-twelve worker results are recorded in
  [`native-resource-audit.md`](native-resource-audit.md).
- This review does not claim that a new kernel, compiler option, or allocation
  change has been benchmarked. It recommends measured experiments; no
  inference kernels were changed as part of this review.

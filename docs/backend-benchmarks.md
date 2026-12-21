# Backend benchmark results

The tables in this Markdown report are static; VS Code's Markdown preview
does not run sorting scripts. For clickable column sorting, open the separate
[sortable HTML report](backend-benchmarks-sortable.html) in a browser. To serve
it locally from the project root, run:

```bash
python3 -m http.server 8765 --directory docs
```

Then open `http://localhost:8765/backend-benchmarks-sortable.html` in a
browser. Keep the server running while using the report. This Markdown file
remains the source of truth for benchmark measurements and explanations.

## Repeated streaming backend matrix (2026-12-18)

The interrupted streaming matrix was resumed and completed with three fresh
CLI processes per configuration. Inputs used seed 41, stream width four, and
the long text and model described below. `RTF` is taken from each engine log;
first-audio and wall time are measured by the checked-in callback harness and
include process startup. The machine is the same six-physical-core i5-10500T
used for the earlier comparisons. Each configuration assigned the stated
worker count to both talker and codec, so 6+6 requests more workers than there
are physical cores and is an oversubscription experiment. See the [glossary](#glossary)
at the end for definitions of the technical terms used in this report.

### First-audio latency and playable outputs

Each WAV link opens or downloads that run's generated audio. Whether it plays
inline depends on the Markdown viewer.

| Backend/path | Workers | Run 1 (s) | Run 2 (s) | Run 3 (s) | Median (s) | Mean (s) | Audio runs 1 / 2 / 3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| CPU overlap | 3+3 | 2.289 | 2.193 | 2.194 | 2.194 | 2.225 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker3-codec3/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker3-codec3/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker3-codec3/stream-4-run-3.wav) |
| CPU overlap | 6+6 | 1.933 | 1.880 | 1.838 | 1.880 | 1.884 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker6-codec6/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker6-codec6/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-cpu-overlap/talker6-codec6/stream-4-run-3.wav) |
| CPU serialized | 3+3 | 2.181 | 2.203 | 2.215 | 2.203 | 2.200 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker3-codec3/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker3-codec3/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker3-codec3/stream-4-run-3.wav) |
| CPU serialized | 6+6 | 1.763 | 1.779 | 1.785 | 1.779 | 1.776 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker6-codec6/stream-4-run-5.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker6-codec6/stream-4-run-6.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-cpu-serialized/talker6-codec6/stream-4-run-7.wav) |
| OpenBLAS overlap, BLAS threads=1 | 3+3 | 2.489 | 2.442 | 2.464 | 2.464 | 2.465 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker3-codec3/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker3-codec3/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker3-codec3/stream-4-run-3.wav) |
| OpenBLAS overlap, BLAS threads=1 | 6+6 | 2.838 | 2.828 | 2.764 | 2.828 | 2.810 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker6-codec6/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker6-codec6/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-openblas-overlap/talker6-codec6/stream-4-run-3.wav) |
| oneMKL overlap | 3+3 | 3.301 | 3.196 | 3.180 | 3.196 | 3.226 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker3-codec3/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker3-codec3/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker3-codec3/stream-4-run-3.wav) |
| oneMKL overlap | 6+6 | 3.254 | 3.174 | 3.165 | 3.174 | 3.198 | [WAV 1](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker6-codec6/stream-4-run-1.wav) · [WAV 2](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker6-codec6/stream-4-run-2.wav) · [WAV 3](../outputs/benchmarks/repeated-long-text/cpp-onemkl-overlap/talker6-codec6/stream-4-run-3.wav) |

**How to read these columns:** “Backend/path” identifies the math backend and
whether talker and codec execution overlapped. “Workers” gives the talker
worker count plus codec worker count. “Run 1”, “Run 2”, and “Run 3” are the
measured launch-to-first-audio times for three separate benchmark processes;
for example, **2.289 s** means the first CPU-overlap 3+3 process emitted its
first audio 2.289 seconds after launch. “Median” is the middle of those three
times, and “Mean” is their arithmetic average. “Audio runs 1 / 2 / 3” links to
the WAV generated by each corresponding run. The serialized CPU 6+6 WAV links
are numbered 5–7 because earlier interrupted/recovery runs used numbers 1–4.

### Process CPU and real-time factor

| Backend/path | Workers | CPU runs 1 / 2 / 3 (%) | CPU median (%) | CPU mean (%) | RTF runs 1 / 2 / 3 | RTF median | RTF mean |
| --- | ---: | --- | ---: | ---: | --- | ---: | ---: |
| CPU overlap | 3+3 | 555.0 / 554.5 / 557.0 | 555.0 | 555.5 | 1.249 / 1.287 / 1.315 | 1.287 | 1.284 |
| CPU overlap | 6+6 | 1079.6 / 1086.3 / 1100.6 | 1086.3 | 1088.8 | 1.313 / 1.282 / 1.248 | 1.282 | 1.281 |
| CPU serialized | 3+3 | 303.2 / 303.2 / 303.3 | 303.2 | 303.2 | 2.061 / 2.072 / 2.079 | 2.072 | 2.071 |
| CPU serialized | 6+6 | 613.0 / 612.7 / 613.3 | 613.0 | 613.0 | 1.408 / 1.445 / 1.467 | 1.445 | 1.440 |
| OpenBLAS overlap, BLAS threads=1 | 3+3 | 714.6 / 711.9 / 713.3 | 713.3 | 713.3 | 1.378 / 1.445 / 1.438 | 1.438 | 1.420 |
| OpenBLAS overlap, BLAS threads=1 | 6+6 | 1093.1 / 1116.0 / 1115.2 | 1115.2 | 1108.1 | 2.071 / 1.962 / 1.984 | 1.984 | 2.006 |
| oneMKL overlap | 3+3 | 544.2 / 543.6 / 545.1 | 544.2 | 544.3 | 1.309 / 1.320 / 1.311 | 1.311 | 1.313 |
| oneMKL overlap | 6+6 | 1075.8 / 1080.2 / 1076.2 | 1076.2 | 1077.4 | 1.297 / 1.279 / 1.284 | 1.284 | 1.287 |

**How to read these columns:** “CPU runs 1 / 2 / 3” lists the process CPU
average for each corresponding run in the first table. “CPU median” and “CPU
mean” summarize those three percentages. CPU percentage is child CPU time
divided by wall-clock time; 100% represents one fully used logical CPU, so
values above 100% mean the process used multiple CPUs on average. “RTF runs 1
/ 2 / 3” lists each run’s real-time factor: synthesis time divided by the
generated audio duration, with lower values indicating faster synthesis.
“RTF median” and “RTF mean” summarize those three values. Run numbers in both
tables refer to the same process and output WAV.

Each row now reports the three measured repetitions, median, and arithmetic
mean for first-audio latency, process CPU average, and RTF. The serialized
6+6 values use three new runs (numbered 5–7 in the output directory) because
that case had extra runs left by recovery from the interrupted matrix. This
keeps every configuration on the same three-run basis. Generated audio
durations differed slightly between backends (about
29.1–30.0 s), so compare RTF rather than wall time alone. CPU utilization was
high for 6+6, but more workers did not improve RTF over 3+3 for the BLAS
backends. These are local directional measurements, not release claims: the
matrix is small, worker affinity was not pinned, and 6+6 exceeds the host's
physical-core budget. The oneMKL path had notably slower first audio despite
similar full-turn RTF; this suggests startup/setup cost deserves separate
investigation.

First audio is wall-clock time from launching the CLI process until the first
audio bytes arrive; it includes process/model startup. Process CPU average is
child CPU time divided by wall time, with 100% representing one fully used
logical CPU. RTF is the engine-reported synthesis time divided by generated
audio duration and excludes process startup. Therefore first-audio latency
and RTF describe different parts of the turn and should not be compared as if
they shared a timing boundary.

CPU overlap at 3+3 and 6+6 had nearly identical mean RTF, while 6+6 used
almost twice the process CPU and produced earlier first audio by about 0.34 s
on average. Since the host has six physical cores, 6+6 oversubscribes it; the
extra CPU use bought little full-turn speed on this backend. The serialized
CPU runs show the same worker-count pattern, but overlap substantially
improved RTF at either worker count, consistent with talker and codec work
making progress concurrently. OpenBLAS was slower than CPU and its 6+6
configuration was markedly worse than 3+3. oneMKL had similar RTF at both
worker counts but first audio was about one second later than CPU overlap.
Across all backends the 6+6 rows averaged roughly 1,076–1,108% CPU, confirming
that they are oversubscribed on this machine. These are three-run local
measurements, not release claims; affinity was not pinned, and run-to-run
variation and backend setup behavior may affect the results.

## Fresh BLIS comparison (2026-12-18)

After BLIS was installed, CPU, OpenBLAS, oneMKL, and BLIS were measured again
with the same long text, seed 41, model pair, reference WAV, stream width
four, and 3+3 / 6+6 worker settings. CPU serialized and BLIS serialized runs
are execution-mode controls. Each row has three fresh-process measured runs; no warm-up samples
were included. The BLIS runs used generic `--backend blas` and confirmed
`vendor=BLIS`; the vendor-checked `--backend blis` alias was added and verified
afterward with a short streamed smoke.

### First-audio latency and WAVs

Each WAV link corresponds to the same-numbered run in that row.

| Backend/path | Workers | First audio runs 1 / 2 / 3 (s) | Median | Mean | Audio runs 1 / 2 / 3 |
| --- | ---: | --- | ---: | ---: | --- |
| CPU overlap | 3+3 | 2.154 / 2.173 / 2.190 | 2.173 | 2.172 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker3-codec3/stream-4-run-3.wav) |
| CPU overlap | 6+6 | 1.847 / 1.846 / 1.804 | 1.846 | 1.832 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-overlap/talker6-codec6/stream-4-run-3.wav) |
| CPU serialized | 3+3 | 2.193 / 2.186 / 2.145 | 2.186 | 2.175 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker3-codec3/stream-4-run-3.wav) |
| CPU serialized | 6+6 | 1.758 / 1.771 / 1.840 | 1.771 | 1.790 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-cpu-serialized/talker6-codec6/stream-4-run-3.wav) |
| OpenBLAS overlap | 3+3 | 2.462 / 2.445 / 2.399 | 2.445 | 2.435 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker3-codec3/stream-4-run-3.wav) |
| OpenBLAS overlap | 6+6 | 2.733 / 2.780 / 2.938 | 2.780 | 2.817 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-openblas-overlap/talker6-codec6/stream-4-run-3.wav) |
| oneMKL overlap | 3+3 | 3.321 / 3.305 / 3.224 | 3.305 | 3.283 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker3-codec3/stream-4-run-3.wav) |
| oneMKL overlap | 6+6 | 3.240 / 3.166 / 3.255 | 3.240 | 3.220 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-onemkl-overlap/talker6-codec6/stream-4-run-3.wav) |
| BLIS overlap | 3+3 | 2.614 / 2.715 / 2.695 | 2.695 | 2.675 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker3-codec3/stream-4-run-3.wav) |
| BLIS overlap | 6+6 | 2.721 / 2.672 / 2.660 | 2.672 | 2.684 | [1](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-comparison-2026-12-18/cpp-blis-overlap/talker6-codec6/stream-4-run-3.wav) |
| BLIS serialized | 3+3 | 2.600 / 2.617 / 2.603 | 2.603 | 2.607 | [1](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker3-codec3/stream-4-run-3.wav) |
| BLIS serialized | 6+6 | 2.597 / 2.539 / 2.567 | 2.567 | 2.568 | [1](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/blis-serialized-2026-12-18/cpp-blis-serialized/talker6-codec6/stream-4-run-3.wav) |
| oneMKL serialized | 3+3 | 3.277 / 3.273 / 3.195 | 3.273 | 3.248 | [1](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker3-codec3/stream-4-run-3.wav) |
| oneMKL serialized | 6+6 | 3.130 / 3.154 / 3.091 | 3.130 | 3.125 | [1](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/onemkl-serialized-2026-12-18/cpp-onemkl-serialized/talker6-codec6/stream-4-run-3.wav) |
| OpenBLAS serialized | 3+3 | 2.417 / 2.388 / 2.392 | 2.392 | 2.399 | [1](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker3-codec3/stream-4-run-1.wav) · [2](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker3-codec3/stream-4-run-2.wav) · [3](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker3-codec3/stream-4-run-3.wav) |
| OpenBLAS serialized | 6+6 | 2.449 / 2.470 / 2.670 | 2.470 | 2.530 | [1](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker6-codec6/stream-4-run-1.wav) · [2](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker6-codec6/stream-4-run-2.wav) · [3](../outputs/benchmarks/openblas-serialized-2026-12-18/cpp-openblas-serialized/talker6-codec6/stream-4-run-3.wav) |

**Columns:** “Workers” is talker + codec workers. The three “First audio”
values are seconds from process launch to the first audio bytes; each is the
same-numbered linked WAV run. “Median” is the middle latency and “Mean” is
their arithmetic average.

### Process CPU and RTF

| Backend/path | Workers | CPU runs 1 / 2 / 3 (%) | CPU median | CPU mean | RTF runs 1 / 2 / 3 | RTF median | RTF mean |
| --- | ---: | --- | ---: | ---: | --- | ---: | ---: |
| CPU overlap | 3+3 | 555.6 / 555.8 / 551.8 | 555.6 | 554.4 | 1.245 / 1.276 / 1.301 | 1.276 | 1.274 |
| CPU overlap | 6+6 | 1096.7 / 1101.2 / 1097.8 | 1097.8 | 1098.6 | 1.257 / 1.245 / 1.243 | 1.245 | 1.248 |
| CPU serialized | 3+3 | 303.3 / 303.5 / 303.5 | 303.5 | 303.4 | 2.039 / 2.042 / 2.058 | 2.042 | 2.046 |
| CPU serialized | 6+6 | 612.9 / 613.4 / 613.2 | 613.2 | 613.2 | 1.456 / 1.477 / 1.473 | 1.473 | 1.469 |
| OpenBLAS overlap | 3+3 | 712.3 / 711.4 / 710.3 | 711.4 | 711.3 | 1.406 / 1.418 / 1.425 | 1.418 | 1.416 |
| OpenBLAS overlap | 6+6 | 1093.2 / 1109.4 / 1093.8 | 1093.8 | 1098.8 | 2.080 / 2.031 / 2.050 | 2.050 | 2.054 |
| oneMKL overlap | 3+3 | 549.3 / 541.3 / 546.4 | 546.4 | 545.7 | 1.326 / 1.328 / 1.311 | 1.326 | 1.322 |
| oneMKL overlap | 6+6 | 1076.2 / 1078.5 / 1082.3 | 1078.5 | 1079.0 | 1.308 / 1.286 / 1.291 | 1.291 | 1.295 |
| BLIS overlap | 3+3 | 568.4 / 568.5 / 567.0 | 568.4 | 568.0 | 1.304 / 1.314 / 1.317 | 1.314 | 1.312 |
| BLIS overlap | 6+6 | 1085.7 / 1084.9 / 1086.6 | 1085.7 | 1085.7 | 1.350 / 1.342 / 1.345 | 1.345 | 1.346 |
| BLIS serialized | 3+3 | 309.5 / 309.2 / 309.5 | 309.5 | 309.4 | 1.998 / 1.999 / 2.006 | 1.999 | 2.001 |
| BLIS serialized | 6+6 | 627.0 / 627.2 / 629.4 | 627.2 | 627.9 | 1.455 / 1.480 / 1.489 | 1.480 | 1.475 |
| oneMKL serialized | 3+3 | 302.6 / 302.7 / 302.8 | 302.7 | 302.7 | 2.044 / 2.049 / 2.043 | 2.044 | 2.045 |
| oneMKL serialized | 6+6 | 609.3 / 609.9 / 609.6 | 609.6 | 609.6 | 1.508 / 1.531 / 1.543 | 1.531 | 1.527 |
| OpenBLAS serialized | 3+3 | 393.2 / 393.4 / 393.5 | 393.4 | 393.4 | 2.038 / 2.032 / 2.040 | 2.038 | 2.037 |
| OpenBLAS serialized | 6+6 | 831.6 / 827.9 / 827.1 | 827.9 | 828.9 | 1.784 / 1.771 / 1.803 | 1.784 | 1.786 |

**Columns:** “CPU runs” are process CPU averages for runs 1–3; 100% is one
logical CPU fully used. “CPU median” and “CPU mean” summarize those runs. “RTF”
is synthesis time divided by generated audio duration, so lower is faster.
“RTF median” and “RTF mean” summarize the corresponding three runs. These run
numbers match the audio links in the first table.

**What these results show:** BLIS at 3+3 reached median RTF 1.314, close to
oneMKL's 1.326 and faster than OpenBLAS's 1.418; CPU overlap remained faster
at 1.276. BLIS median first audio was 2.695 s, later than CPU and OpenBLAS but
earlier than oneMKL. At 6+6, BLIS median RTF rose to 1.345 and average CPU use
exceeded 1,085%, so allocating twice the six-core host's physical core count
did not improve BLIS throughput. Codec queue producer wait was about 2.2–2.5
seconds on BLIS 3+3, which suggests stage balance should be investigated.
These are directional results; no formal listening score was recorded, and
the measurements do not establish safe BLIS thread control when talker and
codec worker counts differ.

The additional BLIS serialized 3+3 row had median RTF 1.999, compared with
1.314 for BLIS overlap at the same worker counts. Its mean process CPU average
was 309.4% versus 568.0% for overlap, consistent with removing concurrent
talker/codec execution. First-audio latency was similar (2.603 s serialized,
2.695 s overlap). The serialized path reported no queued codec frames, as
expected for this execution mode. This is one targeted backend/mode comparison;
no other backend was rerun for it.

At 6+6 workers, BLIS serialized median RTF improved to 1.480 from 1.999 at
3+3, while average CPU use rose from 309.4% to 627.9%. It remained slower than
BLIS overlap at 3+3 (RTF 1.314), with first audio at 2.567 s. The 6+6 setting
oversubscribes the host's six physical cores; the additional workers improved
the serialized result but used substantially more CPU.

The targeted oneMKL serialized runs had median RTF 2.044 at 3+3 and 1.531 at
6+6, compared with overlap medians 1.322 and 1.295 at those worker counts.
Mean CPU use fell from 545.7% to 302.7% at 3+3, and from 1,079.0% to 609.6%
at 6+6. First audio remained close: 3.273 s and 3.130 s serialized versus
3.305 s and 3.240 s overlap. These six runs tested only oneMKL serialized;
they did not rerun CPU, OpenBLAS, BLIS, or oneMKL overlap.

The targeted OpenBLAS serialized runs had median RTF 2.038 at 3+3 and 1.784
at 6+6. First audio was 2.392 s and 2.470 s. CPU use averaged 393.4% and
828.9%, respectively. The 6+6 serialized result was faster than the separate
OpenBLAS 6+6 overlap result (RTF 2.050), while the 3+3 serialized result was
slower than 3+3 overlap (RTF 1.418). These are separate three-run samples;
the difference is a measured observation, not evidence that serialization is
generally faster for OpenBLAS.

The separate warm-up rerun started after the measured comparison and was
stopped at the user's request before completion. Its partial outputs are in
`outputs/benchmarks/blis-comparison-2026-12-18-warmup/` and are excluded here.

## Reproduction notes

The fresh comparison used `tools/run-cpp-backend-matrix.py` with an explicit
`--backend` for each invocation, so each invocation ran only that backend.
The shared inputs were the long-text file, 0.6B Base Q4_K_M talker and codec,
neutral reference WAV, seed 41, and stream width four. Fresh comparison WAVs
and per-run logs are under `outputs/benchmarks/blis-comparison-2026-12-18/`.
See [`tools/README.md`](../tools/README.md) for ready-to-run commands and the
[oneMKL build guide](onemkl-backend-plan.md) for oneMKL setup details.

## Glossary

- **Backend:** The implementation used to run numerical operations on the CPU.
  This report compares the default CPU backend, OpenBLAS, oneMKL, and BLIS.
- **BLIS:** BLAS-like Library Instantiation Software, the CPU math library
  tested here through ggml's generic BLAS device.
- **BLAS:** Basic Linear Algebra Subprograms, a standard interface for common
  matrix and vector calculations used by inference engines.
- **CPU worker:** A software thread assigned work by the inference engine.
  The worker counts here are listed as talker workers + codec workers.
- **First-audio latency:** Time from launching the benchmark process until its
  first audio bytes are emitted. Here it includes process and model startup.
- **Execution mode:** How inference stages are scheduled. `overlap` lets
  talker and codec work proceed concurrently; `serialized` makes codec work
  wait. This is separate from the selected math backend.
- **Logical CPU:** A schedulable processor visible to the operating system.
  A physical CPU core may expose more than one logical CPU through SMT.
- **Mean:** The arithmetic average: add the values and divide by their count.
- **Median:** The middle value after sorting the measurements. With three runs,
  it is the second value in sorted order.
- **oneMKL:** Intel oneAPI Math Kernel Library, a CPU math library that provides
  optimized numerical routines, including BLAS operations.
- **OpenBLAS:** An open source CPU math library implementing BLAS routines.
- **Overlap:** The prototype mode where talker inference and codec decoding can
  run concurrently using separate worker paths.
- **Oversubscription:** Requesting more active CPU workers than the available
  physical cores can run at once, which can increase scheduling contention.
- **Process CPU average:** Child process CPU time divided by wall-clock time.
  100% means one logical CPU was fully used on average; 600% means roughly six
  logical CPUs were used on average.
- **RTF (real-time factor):** Synthesis time divided by the duration of the
  generated audio. RTF below 1 means audio was generated faster than it plays;
  RTF above 1 means generation took longer than playback duration. Lower is
  faster. In the repeated matrix, RTF excludes process startup.
- **SGEMM:** Single-precision general matrix multiplication, a BLAS operation
  used in neural network computation.
- **Serialized:** Mode where codec work waits for talker work to finish instead
  of running concurrently with it.
- **SMT:** Simultaneous multithreading, a CPU feature that lets one physical
  core expose multiple logical CPUs.
- **Streaming width / stream frames:** The maximum number of generated speech
  frames grouped into one codec chunk before audio is emitted. This test used
  width four.
- **Talker:** The model stage that predicts speech-code frames from text and
  voice conditioning.
- **WAV:** A common audio file format. The linked benchmark files contain the
  generated mono, 24 kHz, 16-bit PCM samples.

## Maintenance smoke comparison, 2026-12-21

On an Intel Core i5-10500T, Linux x86-64, GCC 13, CMake Release, CPU backend
with BLAS disabled, overlap execution, affinity 0–5 (one logical CPU per
physical core), 4 talker and 2 codec threads, stream width 8, default audio
queue, speaker-only conditioning and the bundled neutral WAV. The local
Qwen3-TTS 0.6B Base Q4_K_M talker used the 12 Hz Q4_K_M tokenizer. One
resident process per build handled three sequential realtime turns.
See the [probe procedure](../tools/README.md#realtime-regression-probe).

| Build | First audio ms | Samples | Median RTF | Active turns/min | Peak RSS KiB |
| --- | --- | --- | ---: | ---: | ---: |
| Before extraction | 394, 416, 388 | 59520, 63360, 74880 | 1.811 | 12.16 | 3254020 |
| After extraction | 383, 368, 385 | 67200, 69120, 72960 | 1.779 | 11.61 | 3254892 |

These measurements used a local harness around the acceptance helpers.
The checked-in probe reproduces the timing boundaries and was separately
tested. The median first audio changed from 394 to 383 ms. The second sample
set emitted more audio and processed fewer turns per minute. RTF above one
means generation took longer than playback duration. Three unseeded turns
do not establish a speedup or rule out a regression. No backend matrix or
same-model Python comparison was rerun for this structural change.

## GCC and Clang overlap smoke comparison (2026-12-21)

GCC 13.3.0 and Clang 20.1.2 used fresh matching Release builds of the
native CLI with OpenMP disabled. Both linked the same OpenBLAS 0.3.26
pthread library. The CLI logs confirmed explicit CPU or OpenBLAS selection
and overlap in every run. On the i5-10500T, the process used physical CPUs
0–5, three talker threads, three codec threads, stream width four, seed 41
and one OpenBLAS thread. The two-sentence prompt was the opening of the
earlier long text. The model pair and neutral WAV were the same as in the
earlier matrix. Three fresh processes per combination ran serially.

| Backend | Compiler | Engine RTF | First audio s | Wall s | Audio s | CPU % | Peak RSS MiB |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU | GCC | 1.244 | 1.781 | 14.622 | 10.560 | 498.1 | 2694.4 |
| CPU | Clang | 1.240 | 1.793 | 14.810 | 10.720 | 496.2 | 2694.5 |
| OpenBLAS | GCC | 1.806 | 2.210 | 19.368 | 9.920 | 522.7 | 2713.5 |
| OpenBLAS | Clang | 1.790 | 2.195 | 19.783 | 10.240 | 529.2 | 2713.6 |

Each value is the median of three runs. First audio and wall time include
CLI startup. CPU usage sums process time across workers. Clang's median
engine RTF was 0.3% lower on CPU and 0.9% lower on OpenBLAS. Its median wall
time was longer on both backends and it generated more audio with the same
seed. CPU overlap was markedly faster than OpenBLAS overlap for both
compilers on this prompt. The different prompt length and matched OpenMP
setting limit comparisons with the older matrix.

The local logs, input and WAVs are under
[the compiler benchmark output](../outputs/benchmarks/compiler-overlap.urCsQlON/).
The existing [streaming benchmark procedure](../tools/README.md#run-one-c-streaming-benchmark)
describes the driver and metric definitions.


## Rust and C++ WebSocket long-text comparison, seed 42

This local comparison used the same full [garden passage](../tools/fixtures/garden-long-text.txt)
as the earlier long-text benchmark. Both services used seed 42, the same Clang
20.1.2 native build, 0.6B Base Q4_K_M model pair and bundled neutral WAV.
Rust/Cargo was 1.75.0. The i5-10500T process affinity selected physical CPUs
0–5, excluding SMT siblings, with three talker and three codec threads,
stream width four and CPU overlap. OpenMP and BLAS were disabled.

Three paired rounds alternated process order C++/Rust, Rust/C++, C++/Rust.
Each fresh process loaded and conditioned the model, generated one short
warmup and then three measured long turns, for nine turns per service.
Both implementations used a 1 MiB audio queue budget and one active turn.
The C++ conditioning cache was fresh for each process. Native archive,
ggml, model and voice hashes plus resolved library paths were recorded.
Both executables resolved the same ggml files from the same build directory.

Timing starts before sending start and ends at turn_complete. First audio
excludes process initialization and warmup. Peak RSS includes those phases.
Startup plus voice conditioning is measured together, separately from
turn timing. Throughput below is nine turns divided by their summed active
wall times. RTF is end-to-end wall time divided by emitted audio duration.
Each reported median and range covers nine turns. Repeated startup values
come from three fresh processes per service.

| Metric | C++ median (range) | Rust median (range) |
| --- | ---: | ---: |
| First audio s | 0.789 (0.780–0.819) | 0.840 (0.805–1.011) |
| Turn wall s | 33.482 (32.191–33.628) | 33.831 (33.231–34.509) |
| End-to-end RTF | 1.280 (1.231–1.285) | 1.293 (1.270–1.319) |
| Peak RSS MiB | 3138.359 (3138.164–3138.484) | 3135.277 (3135.207–3135.422) |
| Startup plus conditioning s | 3.902 (3.866–3.942) | 3.856 (3.845–4.390) |
| Active turns/minute | 1.807 | 1.774 |


Per-round medians for three turns each are shown below.

| Round | Server | First audio s | Turn wall s | RTF | Peak RSS MiB |
| --- | --- | ---: | ---: | ---: | ---: |
| 1 | cpp | 0.789 | 32.568 | 1.245 | 3138.164 |
| 1 | rust | 0.840 | 33.644 | 1.286 | 3135.277 |
| 2 | cpp | 0.789 | 33.482 | 1.280 | 3138.359 |
| 2 | rust | 0.845 | 33.901 | 1.296 | 3135.207 |
| 3 | cpp | 0.791 | 33.623 | 1.285 | 3138.363 |
| 3 | rust | 0.817 | 33.838 | 1.293 | 3135.422 |


All 18 turns produced identical decoded PCM, with 627,840 samples and 26.16
seconds of audio per turn. The two listening WAV files are byte-identical.
The PCM SHA-256 is
`00f498884ae103dfb88f11f7c9a3fdc4e20a791610df9250064244e7f0f4184e`.

Rust's median turn time was 1.0% higher in this run. Its smaller peak
RSS difference was about 3.1 MiB.
The timing ranges overlap, so this single-workstation check establishes
neither a general speed advantage nor a regression threshold. It provides
no evidence of an audio-quality difference when the native inputs match.

Rust sent 327 audio frames per turn and C++ sent 83 because Rust divides
native callback audio into 4096-byte PCM blocks. The differing frame sizes
are a candidate for measured transport optimization. This experiment does
not isolate their contribution to total time.

The review decision is to keep the C++ service as the stable baseline.
The Rust experiment has passed its bounded-queue, cancellation, recovery,
shutdown and initial comparison checks. Expansion should be driven by
feature or maintenance benefits. A full Rust inference-engine rewrite and
a Rust performance or quality advantage have not been established.
Thermal drift, background activity and process order can affect this small
comparison. No OpenBLAS or other backend was run.

- [Listening sample A](../outputs/benchmarks/rust-cpp-long-seed42/listening-A.wav)
- [Listening sample B](../outputs/benchmarks/rust-cpp-long-seed42/listening-B.wav)
- [All 18 individual measurements](../outputs/benchmarks/rust-cpp-long-seed42/results.json)
- [Native input hashes](../outputs/benchmarks/rust-cpp-long-seed42/manifest.json)
- [Summary and ranges](../outputs/benchmarks/rust-cpp-long-seed42/summary.json)

The executable source was the uncommitted Rust milestones 1–3 on top of
C++ revision `4133d4c`. See the [driver instructions](../tools/README.md#compare-the-rust-and-c-websocket-servers)
to reproduce the method. WAVs, raw logs and machine metadata remain local
ignored artifacts.

# Bus-stop dialogue demo benchmark: CPU 6+6

This is one local CPU run of the ten-line bus-stop dialogue linked from the
root README. The accompanying [audio](../media/bus-stop-cpu-6x6.wav) is the
generated combined WAV; the original reference recordings are not included.

| Setting | Value |
| --- | --- |
| Backend and execution | CPU, overlap |
| Delivery | Dialogue, 10 flushed lines, two personas |
| Worker settings | 6 talker + 6 codec |
| Seed | 11 |
| Model | Qwen3-TTS 0.6B GGUF pair |
| Host | Intel Core i5-10500T, 6 cores / 12 logical CPUs |
| Audio | 39.57 s, 24 kHz, mono, 16-bit PCM |
| Thread sampling | `/proc`, every 500 ms |

## Server turn measurements

Across the ten flushed dialogue lines, mean RTF was **1.276**. TTFA to first
frame codes ranged from **163.6 to 325.7 ms** (mean **208.6 ms**). This is not
time to the first decoded PCM sample. The run completed
with contiguous audio and `turn_complete`.

| Line | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 171.3 | 3.92 | 1.245 | 4882.3 |
| 2 | 251.8 | 2.16 | 1.337 | 2887.2 |
| 3 | 264.1 | 6.40 | 1.244 | 7962.1 |
| 4 | 325.7 | 5.92 | 1.252 | 7412.3 |
| 5 | 173.6 | 2.88 | 1.270 | 3656.3 |
| 6 | 163.6 | 1.84 | 1.315 | 2419.0 |
| 7 | 169.2 | 5.28 | 1.266 | 6684.4 |
| 8 | 171.4 | 2.64 | 1.266 | 3343.4 |
| 9 | 175.7 | 3.28 | 1.267 | 4156.5 |
| 10 | 219.8 | 2.32 | 1.299 | 3013.3 |

## Standalone C++ benchmark

This separate `qwen-tts` run measures the first Sura line with its matching
reference profile. It does not measure persona switching or the complete
dialogue.

| Metric | Value |
| --- | ---: |
| First audio | 1.645 s |
| Wall time | 6.223 s |
| Generated audio | 3.920 s |
| RTF | 1.209 |
| CPU time | 53.202 s |
| CPU use | 854.9% |
| Peak RSS | 2,751,448 KiB |

This is one machine-specific run, not a repeated statistical benchmark. It
uses the same dialogue, seed, worker settings, and host as the OpenBLAS 6+6
sample; see the [OpenBLAS report](bus-stop-openblas-6x6.md) for the paired
run. The speaker/thread observation is anecdotal and documented in
[`docs/noticed-observations.md`](../../docs/noticed-observations.md).

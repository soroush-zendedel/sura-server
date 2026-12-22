# Bus-stop dialogue demo benchmark: OpenBLAS 6+6

This is one local OpenBLAS run of the ten-line bus-stop dialogue linked from
the root README. The accompanying [audio](../media/bus-stop-openblas-6x6.wav)
is the generated combined WAV; the original reference recordings are not
included.

| Setting | Value |
| --- | --- |
| Backend and execution | OpenBLAS CPU backend, overlap |
| Delivery | Dialogue, 10 flushed lines, two personas |
| Worker settings | 6 talker + 6 codec |
| OpenBLAS internal threads | 1 (`OPENBLAS_NUM_THREADS=1`) |
| Seed | 11 |
| Model | Qwen3-TTS 0.6B GGUF pair |
| Host | Intel Core i5-10500T, 6 cores / 12 logical CPUs |
| Audio | 40.37 s, 24 kHz, mono, 16-bit PCM |
| Thread sampling | `/proc`, every 500 ms |

## Server turn measurements

Across the ten flushed dialogue lines, mean RTF was **1.763**. TTFA to first
frame codes ranged from **131.3 to 603.4 ms** (mean **238.0 ms**). This is not
time to the first decoded PCM sample. The run completed
with contiguous audio and `turn_complete`.

| Line | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 181.3 | 3.92 | 1.689 | 6619.4 |
| 2 | 154.8 | 2.16 | 1.728 | 3733.0 |
| 3 | 458.1 | 6.96 | 1.719 | 11967.0 |
| 4 | 603.4 | 6.16 | 1.827 | 11255.1 |
| 5 | 157.7 | 2.88 | 1.734 | 4993.1 |
| 6 | 162.7 | 1.84 | 1.751 | 3221.8 |
| 7 | 163.2 | 5.28 | 1.702 | 8985.5 |
| 8 | 174.9 | 2.64 | 1.795 | 4739.0 |
| 9 | 193.0 | 3.28 | 1.833 | 6010.7 |
| 10 | 131.3 | 2.32 | 1.856 | 4305.7 |

## Standalone C++ benchmark

This separate `qwen-tts` run measures the first Sura line with its matching
reference profile. It does not measure persona switching or the complete
dialogue.

| Metric | Value |
| --- | ---: |
| First audio | 1.835 s |
| Wall time | 8.317 s |
| Generated audio | 3.200 s |
| RTF | 2.115 |
| CPU time | 77.199 s |
| CPU use | 928.2% |
| Peak RSS | 2,759,420 KiB |

This is one machine-specific run, not a controlled comparison against the
CPU 2+2 result. See the [demo guide](../README.md) for the runner and
reproduction command. The speaker/thread observation is anecdotal and
documented in [`docs/noticed-observations.md`](../../docs/noticed-observations.md).

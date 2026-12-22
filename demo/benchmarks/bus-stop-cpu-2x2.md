# Bus-stop dialogue demo benchmark

This is one local CPU run of the ten-line dialogue linked from the root
README. The accompanying [audio](../media/bus-stop-conversation.wav) is the
generated combined WAV; the original reference recordings are not included.

| Setting | Value |
| --- | --- |
| Backend and execution | CPU, overlap |
| Delivery | Dialogue, 10 flushed lines, two personas |
| Worker settings | 2 talker + 2 codec |
| Seed | 11 |
| Model | Qwen3-TTS 0.6B GGUF pair |
| Host | Intel Core i5-10500T, 6 cores / 12 logical CPUs |
| Audio | 39.57 s, 24 kHz, mono, 16-bit PCM |
| Thread sampling | `/proc`, every 500 ms |

## Server turn measurements

Across the ten flushed dialogue lines, mean RTF was **1.794**. TTFA to first
frame codes ranged from **201.1 to 374.8 ms** (mean **293.1 ms**). This is not
time to the first decoded PCM sample. The run completed
with contiguous audio and `turn_complete`.

| Line | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 294.1 | 3.92 | 1.737 | 6809.8 |
| 2 | 283.6 | 2.16 | 1.884 | 4070.3 |
| 3 | 305.1 | 6.40 | 1.746 | 11175.9 |
| 4 | 374.8 | 5.92 | 1.753 | 10380.2 |
| 5 | 289.3 | 2.88 | 1.806 | 5202.3 |
| 6 | 309.5 | 1.84 | 1.865 | 3431.9 |
| 7 | 282.3 | 5.28 | 1.722 | 9090.1 |
| 8 | 292.8 | 2.64 | 1.839 | 4853.8 |
| 9 | 298.2 | 3.28 | 1.786 | 5858.9 |
| 10 | 201.1 | 2.32 | 1.803 | 4183.5 |

## Standalone C++ benchmark

This separate `qwen-tts` run measures the first Sura line with its matching
reference profile. It does not measure persona switching or the complete
dialogue.

| Metric | Value |
| --- | ---: |
| First audio | 1.829 s |
| Wall time | 8.574 s |
| Generated audio | 3.920 s |
| RTF | 1.798 |
| CPU time | 25.149 s |
| Peak RSS | 2,749,124 KiB |

This is one machine-specific run, not a cross-backend comparison. See the
[demo guide](../README.md) for the runner and reproduction command. The
speaker/thread observation is anecdotal and documented in
[`docs/noticed-observations.md`](../../docs/noticed-observations.md).

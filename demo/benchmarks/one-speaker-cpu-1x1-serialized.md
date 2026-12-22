# One-speaker CPU serialized demo

This is one local presentation run with the CPU backend, serialized execution,
one talker worker, one codec worker, dialogue delivery, and seed 11. The line
uses the Sura `curious` profile. The combined output is [available to play](../media/one-speaker-cpu-1x1-serialized.wav).

## Run settings and measurements

| Setting or metric | Value |
| --- | ---: |
| Host CPU | Intel Core i5-10500T, 6 physical cores / 12 logical CPUs |
| Backend / execution mode | CPU / serialized |
| Talker / codec workers | 1 / 1 |
| Delivery / seed | dialogue / 11 |
| Text | “Excuse me, is this where the bus downtown stops?” |
| Sample rate / audio length | 24 kHz mono / 3.92 s |
| Server TTFA to first frame codes / synthesis RTF | 581.5 ms / 3.341 |
| Standalone benchmark first PCM / wall time | 2.558 s / 21.735 s |
| Standalone benchmark RTF | 5.071 |
| Standalone benchmark peak RSS | 2,749,328 KiB |
| Thread sampling interval | 500 ms |

The server TTFA ends at the first frame codes, before the first decoded PCM
sample. The standalone `qwen-tts`
benchmark measures the same text and profile with synchronous codec execution;
its timing includes different startup and measurement boundaries, so compare
the two RTF values with care. This is a single run, not a statistical benchmark
or a comparison against overlap mode. The full local report contains sampled
thread CSVs, charts, logs, and individual WAVs under the ignored
`demo/output/presentation-cpu-1x1-serialized/` directory.

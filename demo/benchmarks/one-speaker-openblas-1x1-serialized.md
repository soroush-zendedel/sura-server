# One-speaker OpenBLAS serialized demo

This is one local presentation run with the OpenBLAS backend, serialized
execution, one talker worker, one codec worker, dialogue delivery, and seed 11.
The line uses the Sura `curious` profile. The combined server output is
[available to play](../media/one-speaker-openblas-1x1-serialized.wav).

## Run settings and measurements

| Setting or metric | Value |
| --- | ---: |
| Host CPU | Intel Core i5-10500T, 6 physical cores / 12 logical CPUs |
| Backend / execution mode | OpenBLAS / serialized |
| Talker / codec workers | 1 / 1 |
| Delivery / seed | dialogue / 11 |
| Text | “Excuse me, is this where the bus downtown stops?” |
| Server audio length | 3.92 s |
| Server TTFA to first frame codes / synthesis RTF | 612.5 ms / 3.183 |
| Standalone benchmark first PCM / wall time | 2.290 s / 23.450 s |
| Standalone benchmark audio length / RTF | 4.48 s / 4.875 |
| Standalone benchmark peak RSS | 2,754,708 KiB |
| Thread sampling interval | 500 ms |

The server TTFA ends at the first frame codes, before the first decoded PCM
sample. The standalone
`qwen-tts` benchmark uses synchronous codec execution and has different startup
and measurement boundaries. Its generated sample is 4.48 seconds, while the
server WAV is 3.92 seconds, so compare the timing and audio outputs with care.
This is one run, not a statistical benchmark or a comparison against overlap
mode. Full local reports, thread samples, charts, and logs are in the ignored
`demo/output/presentation-openblas-1x1-serialized/` directory.

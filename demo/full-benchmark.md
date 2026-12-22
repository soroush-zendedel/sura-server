# Sura server full demo and benchmark report

Generated from `demo/output/` on 2026-12-22 06:32 +0330.
Report-generation host: Intel(R) Core(TM) i5-10500T CPU @ 2.30GHz; 6 physical cores / 12 logical CPUs. Source run folders do not record the host identifier independently.
This report combines the saved server presentation runs, C++ streaming benchmark metrics, audio, and sampled Linux thread activity. It does not rerun inference.

Open the [interactive audio and thread timeline](full-benchmark.html) locally or through GitHub Pages to play each audio alongside its recorded thread capture, follow silence intervals, and compare the independent clocks. GitHub's repository source view does not run this HTML's JavaScript.

## Compare the runs

Lower RTF and TTFA are faster. Long dialogue runs and one-line runs are separate groups: their amount of speech differs, and serialized and overlap modes are distinct configurations. Each result is a single local run, not a statistical average over repeated runs. Server TTFA is the engine's time to first frame codes; standalone first audio is measured when the first PCM bytes arrive.

| Run | Backend / mode | Talker + codec | Lines / speakers | Audio | Mean server RTF | Mean server TTFA to first codes | Standalone RTF | Standalone first PCM | Peak RSS |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| CPU 2+2 overlap · bus-stop conversation | CPU / overlap | 2+2 | 10 / 2 | 39.57 s | 1.794 | 293.1 ms | 1.798 | 1.829 s | 2,749,124 KiB |
| CPU 6+6 overlap · bus-stop conversation | CPU / overlap | 6+6 | 10 / 2 | 39.57 s | 1.276 | 208.6 ms | 1.209 | 1.645 s | 2,751,448 KiB |
| OpenBLAS 6+6 overlap · bus-stop conversation | OpenBLAS / overlap | 6+6 | 10 / 2 | 40.37 s | 1.763 | 238.0 ms | 2.115 | 1.835 s | 2,759,420 KiB |
| CPU 1+1 serialized · one-speaker sample | CPU / serialized | 1+1 | 1 / 1 | 3.92 s | 3.341 | 581.5 ms | 5.071 | 2.558 s | 2,749,328 KiB |
| OpenBLAS 1+1 serialized · one-speaker sample | OpenBLAS / serialized | 1+1 | 1 / 1 | 3.92 s | 3.183 | 612.5 ms | 4.875 | 2.290 s | 2,754,708 KiB |

### Bus-stop server comparison

These three runs use the same ten-line dialogue and seed, with different worker/backend settings. The plotted RTF is the arithmetic mean of the ten server line RTF values.

![Mean per-line server RTF for the bus-stop dialogue](full-benchmark-assets/dialogue-server-rtf.svg)

![Mean server TTFA to first frame codes for the bus-stop dialogue](full-benchmark-assets/dialogue-server-ttfa.svg)

## Listen to each generated conversation

The links point to the combined server output for each run. Standalone benchmark samples are also linked in each run section.

- **CPU 2+2 overlap · bus-stop conversation:** [▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-conversation.wav)
- **CPU 6+6 overlap · bus-stop conversation:** [▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-conversation.wav)
- **OpenBLAS 6+6 overlap · bus-stop conversation:** [▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-conversation.wav)
- **CPU 1+1 serialized · one-speaker sample:** [▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-cpu-1x1-serialized-conversation.wav) · [download](full-benchmark-assets/presentation-cpu-1x1-serialized-conversation.wav)
- **OpenBLAS 1+1 serialized · one-speaker sample:** [▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-openblas-1x1-serialized-conversation.wav) · [download](full-benchmark-assets/presentation-openblas-1x1-serialized-conversation.wav)

## Run details and CPU thread activity

CPU percentage in the charts is normalized so 100% means one fully occupied logical CPU. A process can exceed 100% when several threads run at once. Samples come from `/proc` at the interval listed for each run. Thread names and CPU use show OS activity; they do not prove which speaker a thread belongs to.

### CPU 2+2 overlap · bus-stop conversation

| Setting | Value |
| --- | --- |
| Delivery | dialogue |
| Speakers / dialogue lines | 2 / 10 |
| Seed | 11 |
| Thread sampling interval | 500 ms |
| Per-connection audio queue | 1,048,576 bytes |
| Combined audio format | 24000 Hz, 1 channel(s), 39.57 s, 1,899,404 bytes |

[▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-conversation.wav)
[▶ Play standalone benchmark sample](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-streaming-benchmark.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-streaming-benchmark.wav)

#### Dialogue text and server timings

| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 1 | sura / curious | Excuse me, is this where the bus downtown stops? | 294.1 | 3.92 | 1.737 | 6809.8 |
| 2 | default / neutral | Yeah. I'm waiting for it too. | 283.6 | 2.16 | 1.884 | 4070.3 |
| 3 | sura / embarassed | I've been standing across the street for fifteen minutes. I was so proud of myself for getting here early. | 305.1 | 6.40 | 1.746 | 11175.9 |
| 4 | default / neutral | I got on over there last week. Didn't figure it out till the driver told me it was the last stop. | 374.8 | 5.92 | 1.753 | 10380.2 |
| 5 | sura / amused | Okay, that actually makes me feel a lot better. | 289.3 | 2.88 | 1.806 | 5202.3 |
| 6 | default / neutral | Glad somebody got something out of it. | 309.5 | 1.84 | 1.865 | 3431.9 |
| 7 | sura / gently | Here, come a little closer. Your shoulder's getting soaked. | 282.3 | 5.28 | 1.722 | 9090.1 |
| 8 | default / neutral | Oh, I'm fine. It'll be here in a minute. | 292.8 | 2.64 | 1.839 | 4853.8 |
| 9 | sura / playfully | You trust the bus more than I do. Come on, there's room. | 298.2 | 3.28 | 1.786 | 5858.9 |
| 10 | default / neutral | All right. Thanks. | 201.1 | 2.32 | 1.803 | 4183.5 |

#### Standalone `qwen-tts` streaming measurement

| Metric | Value |
| --- | ---: |
| First audio | 1.829 s |
| Wall time | 8.574 s |
| Generated audio | 3.920 s |
| RTF | 1.798 |
| CPU time / CPU use | 25.149 s / 293.3% |
| Peak RSS | 2,749,124 KiB |
| Stream frame cap | 4 |

#### Dialogue mode · server CPU activity

Sampled 8 TIDs across 136 time points. The highest summed sampled process activity was 403.2% of one logical CPU.

![CPU 2+2 overlap · bus-stop conversation Dialogue mode · server process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-threads-server.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-threads-server.csv)

#### Streaming mode · qwen-tts benchmark CPU activity

Sampled 4 TIDs across 17 time points. The highest summed sampled process activity was 401.6% of one logical CPU.

![CPU 2+2 overlap · bus-stop conversation Streaming mode · qwen-tts process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-threads-benchmark.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-cpu-2x2-dialogue-threads-benchmark.csv)

### CPU 6+6 overlap · bus-stop conversation

| Setting | Value |
| --- | --- |
| Delivery | dialogue |
| Speakers / dialogue lines | 2 / 10 |
| Seed | 11 |
| Thread sampling interval | 500 ms |
| Per-connection audio queue | 1,048,576 bytes |
| Combined audio format | 24000 Hz, 1 channel(s), 39.57 s, 1,899,404 bytes |

[▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-conversation.wav)
[▶ Play standalone benchmark sample](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-streaming-benchmark.wav) · [download](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-streaming-benchmark.wav)

#### Dialogue text and server timings

| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 1 | sura / curious | Excuse me, is this where the bus downtown stops? | 171.3 | 3.92 | 1.245 | 4882.3 |
| 2 | default / neutral | Yeah. I'm waiting for it too. | 251.8 | 2.16 | 1.337 | 2887.2 |
| 3 | sura / embarassed | I've been standing across the street for fifteen minutes. I was so proud of myself for getting here early. | 264.1 | 6.40 | 1.244 | 7962.1 |
| 4 | default / neutral | I got on over there last week. Didn't figure it out till the driver told me it was the last stop. | 325.7 | 5.92 | 1.252 | 7412.3 |
| 5 | sura / amused | Okay, that actually makes me feel a lot better. | 173.6 | 2.88 | 1.270 | 3656.3 |
| 6 | default / neutral | Glad somebody got something out of it. | 163.6 | 1.84 | 1.315 | 2419.0 |
| 7 | sura / gently | Here, come a little closer. Your shoulder's getting soaked. | 169.2 | 5.28 | 1.266 | 6684.4 |
| 8 | default / neutral | Oh, I'm fine. It'll be here in a minute. | 171.4 | 2.64 | 1.266 | 3343.4 |
| 9 | sura / playfully | You trust the bus more than I do. Come on, there's room. | 175.7 | 3.28 | 1.267 | 4156.5 |
| 10 | default / neutral | All right. Thanks. | 219.8 | 2.32 | 1.299 | 3013.3 |

#### Standalone `qwen-tts` streaming measurement

| Metric | Value |
| --- | ---: |
| First audio | 1.645 s |
| Wall time | 6.223 s |
| Generated audio | 3.920 s |
| RTF | 1.209 |
| CPU time / CPU use | 53.202 s / 854.9% |
| Peak RSS | 2,751,448 KiB |
| Stream frame cap | 4 |

#### Dialogue mode · server CPU activity

Sampled 20 TIDs across 98 time points. The highest summed sampled process activity was 1012.8% of one logical CPU.

![CPU 6+6 overlap · bus-stop conversation Dialogue mode · server process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-threads-server.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-threads-server.csv)

#### Streaming mode · qwen-tts benchmark CPU activity

Sampled 12 TIDs across 13 time points. The highest summed sampled process activity was 1164.4% of one logical CPU.

![CPU 6+6 overlap · bus-stop conversation Streaming mode · qwen-tts process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-threads-benchmark.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-cpu-6x6-dialogue-threads-benchmark.csv)

### OpenBLAS 6+6 overlap · bus-stop conversation

| Setting | Value |
| --- | --- |
| Delivery | dialogue |
| Speakers / dialogue lines | 2 / 10 |
| Seed | 11 |
| Thread sampling interval | 500 ms |
| Per-connection audio queue | 1,048,576 bytes |
| Combined audio format | 24000 Hz, 1 channel(s), 40.37 s, 1,937,804 bytes |

[▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-conversation.wav) · [download](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-conversation.wav)
[▶ Play standalone benchmark sample](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-streaming-benchmark.wav) · [download](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-streaming-benchmark.wav)

#### Dialogue text and server timings

| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 1 | sura / curious | Excuse me, is this where the bus downtown stops? | 181.3 | 3.92 | 1.689 | 6619.4 |
| 2 | default / neutral | Yeah. I'm waiting for it too. | 154.8 | 2.16 | 1.728 | 3733.0 |
| 3 | sura / embarassed | I've been standing across the street for fifteen minutes. I was so proud of myself for getting here early. | 458.1 | 6.96 | 1.719 | 11967.0 |
| 4 | default / neutral | I got on over there last week. Didn't figure it out till the driver told me it was the last stop. | 603.4 | 6.16 | 1.827 | 11255.1 |
| 5 | sura / amused | Okay, that actually makes me feel a lot better. | 157.7 | 2.88 | 1.734 | 4993.1 |
| 6 | default / neutral | Glad somebody got something out of it. | 162.7 | 1.84 | 1.751 | 3221.8 |
| 7 | sura / gently | Here, come a little closer. Your shoulder's getting soaked. | 163.2 | 5.28 | 1.702 | 8985.5 |
| 8 | default / neutral | Oh, I'm fine. It'll be here in a minute. | 174.9 | 2.64 | 1.795 | 4739.0 |
| 9 | sura / playfully | You trust the bus more than I do. Come on, there's room. | 193.0 | 3.28 | 1.833 | 6010.7 |
| 10 | default / neutral | All right. Thanks. | 131.3 | 2.32 | 1.856 | 4305.7 |

#### Standalone `qwen-tts` streaming measurement

| Metric | Value |
| --- | ---: |
| First audio | 1.835 s |
| Wall time | 8.317 s |
| Generated audio | 3.200 s |
| RTF | 2.115 |
| CPU time / CPU use | 77.199 s / 928.2% |
| Peak RSS | 2,759,420 KiB |
| Stream frame cap | 4 |

#### Dialogue mode · server CPU activity

Sampled 25 TIDs across 137 time points. The highest summed sampled process activity was 975.8% of one logical CPU.

![OpenBLAS 6+6 overlap · bus-stop conversation Dialogue mode · server process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-threads-server.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-threads-server.csv)

#### Streaming mode · qwen-tts benchmark CPU activity

Sampled 17 TIDs across 17 time points. The highest summed sampled process activity was 1146.0% of one logical CPU.

![OpenBLAS 6+6 overlap · bus-stop conversation Streaming mode · qwen-tts process per-thread CPU usage](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-threads-benchmark.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-bus-stop-openblas-6x6-dialogue-threads-benchmark.csv)

### CPU 1+1 serialized · one-speaker sample

| Setting | Value |
| --- | --- |
| Delivery | dialogue |
| Speakers / dialogue lines | 1 / 1 |
| Seed | 11 |
| Thread sampling interval | 500 ms |
| Per-connection audio queue | 1,048,576 bytes |
| Combined audio format | 24000 Hz, 1 channel(s), 3.92 s, 188,204 bytes |

[▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-cpu-1x1-serialized-conversation.wav) · [download](full-benchmark-assets/presentation-cpu-1x1-serialized-conversation.wav)
[▶ Play standalone benchmark sample](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-cpu-1x1-serialized-streaming-benchmark.wav) · [download](full-benchmark-assets/presentation-cpu-1x1-serialized-streaming-benchmark.wav)

#### Dialogue text and server timings

| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 1 | sura / curious | Excuse me, is this where the bus downtown stops? | 581.5 | 3.92 | 3.341 | 13097.6 |

#### Standalone `qwen-tts` streaming measurement

| Metric | Value |
| --- | ---: |
| First audio | 2.558 s |
| Wall time | 21.735 s |
| Generated audio | 3.920 s |
| RTF | 5.071 |
| CPU time / CPU use | 21.682 s / 99.8% |
| Peak RSS | 2,749,328 KiB |
| Stream frame cap | 4 |

#### Dialogue mode · server CPU activity

Sampled 5 TIDs across 31 time points. The highest summed sampled process activity was 199.8% of one logical CPU.

![CPU 1+1 serialized · one-speaker sample Dialogue mode · server process per-thread CPU usage](full-benchmark-assets/presentation-cpu-1x1-serialized-threads-server.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-cpu-1x1-serialized-threads-server.csv)

#### Streaming mode · qwen-tts benchmark CPU activity

Sampled 2 TIDs across 44 time points. The highest summed sampled process activity was 101.9% of one logical CPU.

![CPU 1+1 serialized · one-speaker sample Streaming mode · qwen-tts process per-thread CPU usage](full-benchmark-assets/presentation-cpu-1x1-serialized-threads-benchmark.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-cpu-1x1-serialized-threads-benchmark.csv)

### OpenBLAS 1+1 serialized · one-speaker sample

| Setting | Value |
| --- | --- |
| Delivery | dialogue |
| Speakers / dialogue lines | 1 / 1 |
| Seed | 11 |
| Thread sampling interval | 500 ms |
| Per-connection audio queue | 1,048,576 bytes |
| Combined audio format | 24000 Hz, 1 channel(s), 3.92 s, 188,204 bytes |

[▶ Play combined output](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-openblas-1x1-serialized-conversation.wav) · [download](full-benchmark-assets/presentation-openblas-1x1-serialized-conversation.wav)
[▶ Play standalone benchmark sample](https://raw.githubusercontent.com/soroush-zendedel/sura-server/main/demo/full-benchmark-assets/presentation-openblas-1x1-serialized-streaming-benchmark.wav) · [download](full-benchmark-assets/presentation-openblas-1x1-serialized-streaming-benchmark.wav)

#### Dialogue text and server timings

| # | Speaker/profile | Text | TTFA to first frame codes (ms) | Audio (s) | RTF | Synthesis (ms) |
| ---: | --- | --- | ---: | ---: | ---: | ---: |
| 1 | sura / curious | Excuse me, is this where the bus downtown stops? | 612.5 | 3.92 | 3.183 | 12476.1 |

#### Standalone `qwen-tts` streaming measurement

| Metric | Value |
| --- | ---: |
| First audio | 2.290 s |
| Wall time | 23.450 s |
| Generated audio | 4.480 s |
| RTF | 4.875 |
| CPU time / CPU use | 23.415 s / 99.8% |
| Peak RSS | 2,754,708 KiB |
| Stream frame cap | 4 |

#### Dialogue mode · server CPU activity

Sampled 16 TIDs across 29 time points. The highest summed sampled process activity was 201.4% of one logical CPU.

![OpenBLAS 1+1 serialized · one-speaker sample Dialogue mode · server process per-thread CPU usage](full-benchmark-assets/presentation-openblas-1x1-serialized-threads-server.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-openblas-1x1-serialized-threads-server.csv)

#### Streaming mode · qwen-tts benchmark CPU activity

Sampled 2 TIDs across 47 time points. The highest summed sampled process activity was 102.0% of one logical CPU.

![OpenBLAS 1+1 serialized · one-speaker sample Streaming mode · qwen-tts process per-thread CPU usage](full-benchmark-assets/presentation-openblas-1x1-serialized-threads-benchmark.svg)

[Download raw thread samples (CSV)](full-benchmark-assets/presentation-openblas-1x1-serialized-threads-benchmark.csv)

## Dialogue pause and next-line TTFA

Each reported pause is an exact span of zero-valued PCM added after one line; the server does not sleep for this duration. The engine resets its timer for each synthesis call and records TTFA when the first frame codes are ready. The captured presentation client sends each next line only after receiving that pause's `silence_inserted` event, so its next-line TTFA starts after the silence packets were sent. These saved runs therefore show no overlap between next-line TTFA and emission of the preceding silence packets. The pause and TTFA values are different measurements; a longer pause does not hide or subtract TTFA.

The presentation client collects the stream into a WAV rather than playing it during synthesis. A realtime client with buffered playback might still be audibly playing silence while later inference runs; these captures have no playback-device timestamps to establish that overlap. The values below compare durations only; they do not measure downstream playback overlap.

| Run | Pause after line | Requested silence (ms) | Next-line TTFA (ms) | Silence minus TTFA (ms) |
| --- | ---: | ---: | ---: | ---: |
| CPU 2+2 overlap | 1 | 220 | 283.6 | -63.6 |
| CPU 2+2 overlap | 2 | 350 | 305.1 | +44.9 |
| CPU 2+2 overlap | 3 | 450 | 374.8 | +75.2 |
| CPU 2+2 overlap | 4 | 230 | 289.3 | -59.3 |
| CPU 2+2 overlap | 5 | 220 | 309.5 | -89.5 |
| CPU 2+2 overlap | 6 | 600 | 282.3 | +317.7 |
| CPU 2+2 overlap | 7 | 260 | 292.8 | -32.8 |
| CPU 2+2 overlap | 8 | 180 | 298.2 | -118.2 |
| CPU 2+2 overlap | 9 | 420 | 201.1 | +218.9 |

**Silence check — CPU 2+2:** 9/9 saved silence WAVs contain exactly the requested count of zero PCM16 samples at 24 kHz mono; 2.93 seconds of pauses are present in the combined audio timeline.

| CPU 6+6 overlap | 1 | 220 | 251.8 | -31.8 |
| CPU 6+6 overlap | 2 | 350 | 264.1 | +85.9 |
| CPU 6+6 overlap | 3 | 450 | 325.7 | +124.3 |
| CPU 6+6 overlap | 4 | 230 | 173.6 | +56.4 |
| CPU 6+6 overlap | 5 | 220 | 163.6 | +56.4 |
| CPU 6+6 overlap | 6 | 600 | 169.2 | +430.8 |
| CPU 6+6 overlap | 7 | 260 | 171.4 | +88.6 |
| CPU 6+6 overlap | 8 | 180 | 175.7 | +4.3 |
| CPU 6+6 overlap | 9 | 420 | 219.8 | +200.2 |

**Silence check — CPU 6+6:** 9/9 saved silence WAVs contain exactly the requested count of zero PCM16 samples at 24 kHz mono; 2.93 seconds of pauses are present in the combined audio timeline.

| OpenBLAS 6+6 overlap | 1 | 220 | 154.8 | +65.2 |
| OpenBLAS 6+6 overlap | 2 | 350 | 458.1 | -108.1 |
| OpenBLAS 6+6 overlap | 3 | 450 | 603.4 | -153.4 |
| OpenBLAS 6+6 overlap | 4 | 230 | 157.7 | +72.3 |
| OpenBLAS 6+6 overlap | 5 | 220 | 162.7 | +57.3 |
| OpenBLAS 6+6 overlap | 6 | 600 | 163.2 | +436.8 |
| OpenBLAS 6+6 overlap | 7 | 260 | 174.9 | +85.1 |
| OpenBLAS 6+6 overlap | 8 | 180 | 193.0 | -13.0 |
| OpenBLAS 6+6 overlap | 9 | 420 | 131.3 | +288.7 |

**Silence check — OpenBLAS 6+6:** 9/9 saved silence WAVs contain exactly the requested count of zero PCM16 samples at 24 kHz mono; 2.93 seconds of pauses are present in the combined audio timeline.

## Reading the results

The dialogue comparison chart covers CPU 2+2 overlap, CPU 6+6 overlap, and OpenBLAS 6+6 overlap under the same ten-line input. The serialized one-speaker samples are shown separately because they use one line and a different execution mode. Server RTF and standalone benchmark RTF are separate measurements with different timing boundaries; do not treat them as interchangeable.

For the bus-stop run, the user-reported thread observation is that one speaker appeared to use one talker and one codec thread, with two speakers appearing to use two of each. The samples show thread names and CPU load but cannot attribute workers to speakers. See the [documented observation](../docs/noticed-observations.md#apparent-inference-threads-per-dialogue-speaker).

Raw logs and individual line audio remain in local `demo/output/`. The report bundles combined audio, benchmark audio, charts, and thread CSVs under `demo/full-benchmark-assets/` so this report does not depend on ignored local output paths.

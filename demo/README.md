# Conversation demos

This folder contains runnable, reviewable demos. The current conversation
runner generates the same ten-turn “Half an Umbrella” dialogue with default
and Sura voices. It writes a combined WAV, one WAV per spoken segment, JSON
metadata, and silence WAVs. It uses the project's
WebSocket client helper and Python's standard library.

## Third-party reference voice

The female-sounding Sura voice in the bus-stop demo uses reference recordings
from the upstream RealtimeTTS test assets in
[`tests/emotional_wavs`](https://github.com/KoljaB/RealtimeTTS/tree/master/tests/emotional_wavs).
Those recordings were not created by this project, and we do not claim to own
the voice or recordings. RealtimeTTS's source code is marked Apache-2.0 in its
[license](https://github.com/KoljaB/RealtimeTTS/blob/master/LICENSE), but the
upstream [licensing clarification](https://github.com/KoljaB/RealtimeTTS/blob/master/LICENSING_ADDENDUM.md)
says that voices and reference audio can have separate terms. We have not
found a specific license or permission notice for these recordings.

The original upstream WAV files are not included or redistributed in this
repository. They were used locally as inference-time reference audio to
condition speech generation for this demo; they were not used to train or
fine-tune model weights. If the recording's owner or another rights holder
asks us to remove this demo's use of the voice, we will remove the demo and
its generated audio files from this repository and from any other publication
or distribution channels where we are able to remove them.

## Reusable presentation and benchmark runner

`presentation-run.py` accepts supplied text or the shared two-person bus-stop
dialogue, starts the matching server, records per-thread CPU samples as CSV,
and creates SVG thread-activity charts. It also runs a standalone C++ streaming
benchmark. With `--preset bus-stop`, that benchmark measures the first Sura
line only; it does not model the profile switches and pauses in the full
conversation. The generated `presentation.md` has Markdown tables for run
settings, dialogue lines, audio files, benchmark metrics, and sampled threads.
The default sample interval is 1000 ms; set `--sample-interval-ms 500` for
half-second samples, or choose any value of at least 100 ms.

```sh
python3 demo/presentation-run.py \
  --preset bus-stop --backend cpu --threads 2 --codec-threads 2 \
  --delivery-mode dialogue --seed 11 --sample-interval-ms 500 \
  --server-binary build/release/sura-server \
  --models-dir /path/to/Qwen3-TTS-0.6B-GGUF \
  --personas-dir ../personas \
  --output-dir demo/output/presentation-bus-stop-cpu-2x2-dialogue
```

The binary's sibling `qwen-tts` executable is used for the benchmark. Outputs
include conversation and benchmark WAVs, metadata/logs, `threads-server.csv`,
`threads-benchmark.csv`, and per-thread SVG plots. The CSV columns include UTC
time, elapsed seconds, process role, PID, TID, thread name, CPU percentage, and
logical CPU number. These rows can be used as input to a future animation.
The runner's queue default is 1 MiB, matching the server helper. Dialogue
delivery also has a separate 1 MiB per-segment limit; one long input is one
segment, so use realtime delivery for long text. The bus-stop preset uses
separate short dialogue lines. `--max-audio-queue-bytes` configures the
per-connection queue (65536 through 67108864) but does not change the dialogue
segment limit.
The user-reported speaker/thread observation is recorded in
[`docs/noticed-observations.md`](../docs/noticed-observations.md#apparent-inference-threads-per-dialogue-speaker).

## Build the full visitor report

After creating presentation runs, build one portable comparison report from
every complete subfolder in `demo/output/`:

```sh
python3 -B demo/demo-full-benchmark.py
```

This does not rerun inference. It reads each run's presentation report,
metadata, streaming metrics, combined and benchmark WAVs, and thread CSVs. It
creates [`full-benchmark.md`](full-benchmark.md), copies the WAV and CSV
evidence into `full-benchmark-assets/`, and creates per-run server and
benchmark thread charts plus comparable bus-stop summary charts. It also
creates [`full-benchmark.html`](full-benchmark.html), an interactive companion
with paired audio/thread replay controls, an audio-playback clock,
speaker/silence timeline, capture-time cursor scaled to finish with each WAV,
per-line server TTFA and synthesis measurements, and full-screen chart
controls. The scaled cursor is a visual comparison and does not claim exact
event alignment with the original generation run.
Open the HTML locally in a browser, or serve it through GitHub Pages for a web
player; GitHub's repository file view does not run its JavaScript. The report
and generated assets are portable tracked artifacts; raw logs and individual
line WAVs remain in ignored `output/` folders. Run the command again after
adding or replacing local presentation runs to refresh the outputs.

The individual tracked demos and benchmark summaries are:

- [CPU 2+2 overlap conversation](media/bus-stop-conversation.wav) · [report](benchmarks/bus-stop-cpu-2x2.md)
- [CPU 6+6 overlap conversation](media/bus-stop-cpu-6x6.wav) · [report](benchmarks/bus-stop-cpu-6x6.md)
- [OpenBLAS 6+6 overlap conversation](media/bus-stop-openblas-6x6.wav) · [report](benchmarks/bus-stop-openblas-6x6.md)
- [CPU 1+1 serialized sample](media/one-speaker-cpu-1x1-serialized.wav) · [report](benchmarks/one-speaker-cpu-1x1-serialized.md)
- [OpenBLAS 1+1 serialized sample](media/one-speaker-openblas-1x1-serialized.wav) · [report](benchmarks/one-speaker-openblas-1x1-serialized.md)

The [full report](full-benchmark.md) compares all five. Original run logs and
individual dialogue-line WAVs remain in local `demo/output/` and are ignored
by Git.

## Requirements

- A `sura-server` executable built for the selected backend. The OpenBLAS
  variant requires the OpenBLAS build from the matching release archive; pass
  `--backend blas` to that binary. The CPU variant uses the CPU build and
  `--backend cpu`.
- The compatible Qwen model pair in `models/`, or provide `--models-dir`.
  Model files are not downloaded by this demo.
- The bundled `default` persona and the `sura` persona profiles referenced by
  the dialogue. If local Sura voice recordings are absent, install/provision
  those profiles and their reference text files separately. The demo requires
  reference text for each selected profile.
- Python 3.10 or newer. No third-party Python packages are required.

## Run CPU overlap

```sh
python3 demo/default-and-sura-conversation-demo.py \
  --backend cpu --execution-mode overlap \
  --server-binary ./build/sura-server
```

For a complete CPU presentation run with six talker and six codec workers:

```sh
python3 demo/presentation-run.py \
  --preset bus-stop --backend cpu --threads 6 --codec-threads 6 \
  --delivery-mode dialogue --seed 11 --sample-interval-ms 500 \
  --server-binary build/release/sura-server \
  --models-dir /path/to/Qwen3-TTS-0.6B-GGUF \
  --personas-dir ../personas \
  --output-dir demo/output/presentation-bus-stop-cpu-6x6-dialogue
```

## Run one-speaker CPU serialized mode

The reusable presentation runner accepts `--execution-mode serialized` as well
as its default `overlap` mode. For serialized runs, its standalone
`qwen-tts` benchmark also enables `--synchronous-codec` so the server run and
benchmark use the same execution mode. A short single-line example is:

```sh
python3 demo/presentation-run.py \
  --text "Excuse me, is this where the bus downtown stops?" \
  --persona sura --emotion curious --backend cpu --execution-mode serialized \
  --threads 1 --codec-threads 1 --delivery-mode dialogue --seed 11 \
  --sample-interval-ms 500 \
  --server-binary build/release/sura-server \
  --models-dir /path/to/Qwen3-TTS-0.6B-GGUF \
  --personas-dir ../personas \
  --output-dir demo/output/presentation-cpu-1x1-serialized
```

## Run OpenBLAS overlap

Use the `sura-server` executable from the OpenBLAS release archive or an
OpenBLAS-enabled build:

```sh
python3 demo/default-and-sura-conversation-demo.py \
  --backend blas --execution-mode overlap \
  --server-binary /path/to/openblas/sura-server
```

To create a complete bus-stop presentation run with six talker and six codec
workers, pin OpenBLAS's internal worker count to one:

```sh
OPENBLAS_NUM_THREADS=1 python3 demo/presentation-run.py \
  --preset bus-stop --backend blas --threads 6 --codec-threads 6 \
  --delivery-mode dialogue --seed 11 --sample-interval-ms 500 \
  --server-binary build/release-openblas/sura-server \
  --models-dir /path/to/Qwen3-TTS-0.6B-GGUF \
  --personas-dir ../personas \
  --output-dir demo/output/presentation-bus-stop-openblas-6x6-dialogue
```

Choose `--delivery-mode realtime` to receive native audio chunks as they are
generated, or `--delivery-mode dialogue` to receive audio after each line is
flushed. The demo defaults to `dialogue`.

The demo checks `/v1/info` and stops with an error if the running server's
backend, execution mode, or reference-conditioning mode differs from the
requested settings. Both commands use turn seed `29` by default so the same
seed is sent to each backend; choose another seed with `--seed N` or use
`--seed -1` for random generation. The effective seed is recorded in the JSON
metadata. The two default output directories are separate:

- `outputs/default-sura-conversation-cpu-overlap/`
- `outputs/default-sura-conversation-blas-overlap/`

Both are ignored by Git. Choose another directory with `--output-dir` when
you want to keep a named run. You can also omit `--server-binary` to use an
already running local server; it must be reachable at the selected `--host`
and `--port` and match the requested backend and mode.

For details about the WebSocket client helper and its other options, see
[`tools/README.md`](../tools/README.md#test-ordered-persona-and-emotion-changes).

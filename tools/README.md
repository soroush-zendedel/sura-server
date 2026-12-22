# Benchmark tools

This folder contains command-line drivers for measuring the Qwen C++ engine
and, for comparison, an existing Sura Python installation. These scripts are
for local experiments; they are not part of the `sura-server` runtime. The
project requirements and acceptance criteria remain authoritative in the
[main README](../README.md), and benchmark findings are summarized in
[`docs/backend-benchmarks.md`](../docs/backend-benchmarks.md).

## Requirements

- Linux with Python 3.10 or later. The scripts use only Python standard
  library modules.
- Built `qwen-tts` CLI executables with the CPU backend and whichever optional
  backends you intend to compare. For a oneMKL build, activate oneAPI in the
  shell before running the benchmark.
- A compatible Base Q4_K_M talker GGUF, 12 Hz tokenizer/codec GGUF, reference
  WAV, and UTF-8 benchmark text file.
- Enough memory for the model and its runtime. Each measured repetition starts
  a separate CLI process and loads the models again.

For Ubuntu/Debian, install the optional native backend development package
you intend to link:

```bash
sudo apt update
sudo apt install libopenblas-dev  # OpenBLAS
sudo apt install libblis-pthread-dev  # BLIS, Ubuntu 24.04 package
```

For Intel oneMKL, use the [oneMKL installation instructions](../docs/onemkl-backend-plan.md#installation-and-activation)
and activate oneAPI in the shell before configuring and running its binary.
The OpenBLAS, BLIS, and oneMKL variants are separate build trees; a binary
uses the BLAS vendor it was linked against.

Ubuntu's package does not provide `blis.pc`; verify the package's header and
library locations and pass the header directory to CMake as shown below.

## Smoke-check the local WebSocket service

After starting `sura-server`, verify its WebSocket v1 handshake, readiness,
and basic request validation with the standard-library Python client:

```bash
python3 tools/websocket-smoke.py --host 127.0.0.1 --port 1129
```

It also runs against a service that is listening but not ready because model
or persona assets could not be loaded. See
[`docs/websocket-protocol.md`](../docs/websocket-protocol.md) for wire details.

## Listen to a live WebSocket turn

`realtime-playback.py` connects directly to `/v1/tts`, submits a text turn,
and plays each received PCM frame as it arrives. It uses the local system audio
device through the optional `sounddevice` Python package and PortAudio; it does
not require VLC or Docker. Install the optional client dependency with
`python3 -m pip install sounddevice`, make sure an output device is available,
then run:

```sh
python3 tools/realtime-playback.py \
  --persona default --emotion neutral \
  "Hello. This speech should begin playing before synthesis finishes."
```

For a dialogue listening check, provide ordered voice segments. The client
switches profiles between lines and inserts 650 ms of actual zero-valued PCM
between them by default, giving the listener a pause at each dialogue/flush
boundary:

```sh
python3 tools/realtime-playback.py \
  --voice-segment 'default/neutral=Wait, did you hear that? There is something by the bridge.' \
  --voice-segment 'sura/curious=I see it! It is a little puppy.' \
  --voice-segment 'default/neutral=Let us get him somewhere warm.'
```

Set `--pause-between-segments-ms 0` to remove those intentional pauses, or
choose another value up to 60000 ms. `--startup-buffer-ms` controls the
initial device prebuffer (250 ms by default); received dialogue audio is not
held for an increasing adaptive target. Any later empty-buffer wait is
reported, so you can distinguish the intentional line pause from audio that
has not arrived yet. Before each dialogue segment's audio, the script compares
the server's flushed text with the text it submitted and checks the reported
sequence range. To avoid terminal output in the receive path, the default
prints verified text and sequence ranges once in the final JSON. Add
`--print-text-live` to print each `TEXT MATCH` as it arrives; that option may
slow receive/playback.
This verifies the server/client text and sequence association; actual subtitle
rendering and audible synchronization still depend on the playback device.

Use `--host` and `--port` for another server. `dialogue` is the default and
waits for each flushed server-side text segment to finish synthesis before
its audio is delivered. Choose `--delivery-mode realtime` to receive chunks
as native inference produces them. The playback client has a bounded 1 MiB
queue. Realtime mode has no `segment_ready` event, so text/audio association is
reported as unavailable in that mode. The server requires every selected persona/profile to exist in its
catalog. Audio remains 24 kHz mono signed PCM16.

## Browser playback through the WebRTC prototype

The optional `webrtc-gateway.py` tool adapts the existing server WebSocket API
for a browser. Its page loads the server persona/profile catalog, lets each
dialogue line select a speaker and enter text, and plays the ordered
conversation. WebSocket continues to carry turn controls, generated PCM, and
`segment_ready` text/profile metadata between the gateway and `sura-server`;
the gateway forwards audio as WebRTC media and captions over a data channel.
Before sending text upstream, it normalizes line endings and collapses
repeated blank-line separators into one paragraph boundary. The browser
connection can play multiple conversations sequentially. Save and reload a
version 1 JSON history, preload one with `--conversation-file`, or export a
readable HTML transcript. Conversations autosave to a local SQLite database;
the gateway also exposes `POST /api/current/messages` so another script can
append a message to the selected conversation and see it appear in the page.
As audio segments arrive, the matching chat message is highlighted as playing;
the page has no floating caption overlay. Each message has a Play button for
listening to that message alone; it changes to Stop while that message is
active. The composer Play/Stop button controls the
full conversation. Clicking Send adds a message with zero pause afterward;
holding Send sets that message's pause from the hold duration (up to 60 seconds).
The pause can be edited later from the message information or edit menu. The
compact top bar has Status and Messages buttons, including received captions;
history, file actions, and the default pause are in the hamburger menu. The
composer is one compact row with a persona/emotion picker and Play on the left,
the message field in the center, and Send on the right. Holding Send shows a
small live duration hint. Click
the conversation title to rename it; a message's ellipsis/right-click menu can
edit, insert, or delete it. Stop pauses local playback immediately and requests
gateway cancellation; the composer remains busy until the gateway reports a
terminal status because native inference may need to return first.
Override the database location with `--conversation-db`. This does not add
WebRTC to the C++ server and remains a local development prototype. See [the gateway
guide](../docs/webrtc-gateway.md) for the JSON shape, optional dependencies,
launch commands, HTTP API, limits, and current verification.

## Test ordered persona and emotion changes

`websocket-profile-switch-test.py` behaves as a client: it reads the live
catalog and server info, opens one WebSocket turn, sends each text segment,
changes persona emotion between segments, and validates `profile_changed`
sequence boundaries and complete PCM audio. It saves one WAV per segment, a
combined WAV, and JSON metadata. The server loads matching profile transcripts
from `reference_texts.json` or a sibling `.txt`; this script can require local
transcripts for every selected profile.

Run against an already-running CPU server:

```sh
python3 tools/websocket-profile-switch-test.py \
  --backend cpu --persona sura --require-reference-texts \
  --segment 'cheerful=This text will use the cheerful reference voice.' \
  --segment 'sadness=This next text switches to the sad reference voice.' \
  --segment 'excited=This final text switches to the excited reference voice.' \
  --output-dir outputs/profile-switching/manual-cpu
```

The first segment selects the initial emotion. Before each later segment, the
client sends a `profile` control and waits for its sequence boundary event.
`--backend` checks the backend reported by `/v1/info`; it is not a request
field in the WebSocket protocol. If supplied, `--execution-mode` checks the
active executor mode; its values are `overlap` and `serialized`. With
`--start-server`, it passes that mode to the executable and defaults to
`overlap`; otherwise it verifies the already-running server when the option is
supplied. Both settings are kept independent.

Pass `--seed N` to set the WebSocket turn seed (valid values are `-1` or
`0..9223372036854775807`). If omitted, the server's configured default seed is
used and the accepted seed is recorded in the result metadata.
When launching a server, `--max-audio-queue-bytes` sets its per-connection
audio queue bound (allowed range `65536..67108864`, default `1048576`).

Select delivery behavior on the turn with `--delivery-mode dialogue` (the
default) or `--delivery-mode realtime`. The test client checks the accepted
mode and validates dialogue `segment_ready` sequence ranges. Use the realtime
choice when comparing current chunk-as-produced output against default
dialogue buffering.

For dialogue across personas, use `--voice-segment PERSONA/EMOTION=TEXT`
instead of `--segment`. The client checks each persona/profile against the
catalog and accepts either a `reference_texts.json` entry or a sibling `.txt`
transcript:

```sh
python3 tools/websocket-profile-switch-test.py \
  --backend cpu --require-reference-texts \
  --voice-segment 'default/neutral=The male default voice speaks here.' \
  --voice-segment 'sura/curious=Sura replies with her curious profile.' \
  --silence-after-ms 650 \
  --output-dir outputs/profile-switching/two-personas
```

The script can launch the server itself, which lets a test select the server
backend and thread settings:

```sh
python3 tools/websocket-profile-switch-test.py \
  --start-server --server-binary build/sura-server \
  --backend cpu --execution-mode overlap \
  --threads 3 --codec-threads 3 --stream-frames 4 \
  --persona sura --require-reference-texts \
  --segment 'cheerful=This text will use the cheerful reference voice.' \
  --segment 'sadness=This next text switches to the sad reference voice.' \
  --segment 'excited=This final text switches to the excited reference voice.'
```

Select `--backend blas` only with a server binary built with BLAS support. If
the script launches the server, it writes its log beside the WAVs and stops
the server after the check. Without `--start-server`, the existing server is
left running.

Insert and validate a one-second silence interval after each segment with
`--silence-after-ms`. Repeat it once to apply the same duration to every
segment, or provide one value per segment. Silence WAVs are saved separately
and are also present in the combined and segment WAVs:

```sh
python3 tools/websocket-profile-switch-test.py \
  --backend cpu --persona sura --require-reference-texts \
  --segment 'cheerful=Hello, then pause.' \
  --segment 'sadness=Continue after the pause.' \
  --silence-after-ms 1000 \
  --output-dir outputs/profile-switching/silence-cpu
```

## Generate a one-minute Sura story sample

`sura-one-minute-conversation.py` runs a short story through one Sura turn.
It starts with Sura's `neutral` profile, then switches to `curious`, `nervous`,
`relieved`, and `cheerful` as the story changes, inserting a pause after each
beat. It uses the configurable client above to validate ordering and write a
combined WAV, per-emotion WAVs, separate silence WAVs, and JSON metadata.

Connect it to an already-running CPU server:

```sh
python3 tools/sura-one-minute-conversation.py \
  --backend cpu --output-dir outputs/sura-one-minute-conversation
```

To launch a server for the run, add `--server-binary build/sura-server`.
The optional `--models-dir`, `--personas-dir`, `--cache-dir`, `--threads`,
`--codec-threads`, and `--stream-frames` flags configure that launched server.
Use `--pause-ms` to change the silence inserted at each story beat.

Recorded local CPU run: the sample completed with five ordered profiles,
five 900 ms zero-PCM pauses, continuous audio sequences, and `turn_complete`.
The resulting combined WAV is 55.06 seconds; the complete output set is in
`outputs/sura-one-minute-conversation/`. The selected profiles all had
transcripts in Sura's `reference_texts.json`.

## Generate a default-and-Sura conversation

`default-sura-conversation.py` creates a back-and-forth story. The default male
persona uses its only profile, `neutral`; Sura answers with `curious`,
`nervous`, `relieved`, and `cheerful`. Both speakers share one turn, with a
profile control between every line and a short silence after each line.

Run against an existing CPU server:

```sh
python3 tools/default-sura-conversation.py \
  --backend cpu --output-dir outputs/default-sura-conversation
```

Add `--server-binary build/sura-server` to launch a server for the run. The
default voice uses `personas/default/neutral.txt`; Sura's emotion references
are checked against `personas/sura/reference_texts.json`. The output contains
a combined WAV, one WAV per dialogue line, separate silence WAVs, metadata,
and the server log when this script launches the service.
`--reference-conditioning` defaults to `speaker-only`; choose `icl` to include
each profile's matched transcript and cached RVQ codes in generation. The
client verifies the active mode reported by `/v1/info` before starting.

For an OpenBLAS ICL comparison, use a BLAS-enabled server binary:

```sh
python3 tools/default-sura-conversation.py \
  --backend blas --reference-conditioning icl \
  --server-binary build-openblas/sura-server \
  --output-dir outputs/default-sura-conversation-openblas-icl
```

Recorded local CPU run: the sample completed at 63.84 seconds with seven
ordered speaker/profile switches, eight 650 ms zero-PCM pauses, continuous
audio sequences, and `turn_complete`. The default persona's sibling transcript
and all four selected Sura transcripts were found. WAVs and metadata are in
`outputs/default-sura-conversation/`.

With valid model and persona assets loaded, run the native WebSocket acceptance
checks:

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129
```

This generates a short audio turn, validates the binary PCM frame sequence,
exercises input backpressure and cancellation fencing, and checks disconnect
recovery. It uses a long prompt for the cancellation stress case, so native
prefill may make that check take more than a minute. It does not saturate the
output queue; see the [protocol guide](../docs/websocket-protocol.md) for the
scope and recorded result.

To check synthesis seeds, start a ready server with `SURA_SEED=41` and run

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 --only-seed
```

The check rejects malformed values, tests the range boundaries and compares
four realtime turns on one connection. It expects byte-identical PCM for
inherited and explicit seed 41, and a different take for seed 42.

Run only the two-client admission check or the disconnect-during-inference
recovery check with:

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-concurrency
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-disconnect-during-inference
```

For output-queue pressure, start the server with a smaller bound such as
`--max-audio-queue-bytes 65536`, leave the client unread during generation,
and sample server memory with:

```sh
SERVER_PID="$(pgrep -n -f 'sura-server --talker')"
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-output-backpressure --pid "$SERVER_PID" \
  --audio-queue-bytes 65536 --stall-seconds 45
```

The acceptance client requires Linux `/proc` for RSS measurement. It verifies
the `output_backpressure` response, that no later audio is sent for the failed
turn, and that a later turn can be admitted. Both the 65,536-byte configured
limit and the 1 MiB default have passed this check.
To check the normal 1 MiB default, start the server without
`--max-audio-queue-bytes`, set `--websocket-idle-timeout-seconds 900`, and
redirect stderr to a log file. Pass `--audio-queue-bytes 1048576` and
`--log-file` to the client; it uses a longer utterance and starts reading as
soon as the server logs the queue overflow.

For a process restart check, stop the server with SIGINT, start it again with
the same model/persona arguments, and run `tools/websocket-smoke.py` to confirm
that it returns to `ready`. This verifies startup readiness; it does not test
Docker or persistent asset state.

To repeat only the check that cancels after receiving its first audio frame:

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-cancel-after-audio
```

The examples below assume the repository root is the current directory and
that model files are stored under `models/`. Set `BENCH_ROOT` if you run them
from another directory. Change the build directory names if your CMake build
uses different locations.

```bash
export BENCH_ROOT="$(pwd)"
export TALKER="$BENCH_ROOT/models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf"
export CODEC="$BENCH_ROOT/models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf"
export REF_WAV="$BENCH_ROOT/personas/default/neutral.wav"
export TEXT_FILE="$BENCH_ROOT/outputs/long_text.txt"
```

Confirm that the input files and CLI executables exist before starting a long
run:

```bash
test -r "$TALKER" && test -r "$CODEC" && test -r "$REF_WAV" && test -r "$TEXT_FILE"
test -x "$BENCH_ROOT/build-cpu/qwen-tts"
test -x "$BENCH_ROOT/build-openblas/qwen-tts"
test -x "$BENCH_ROOT/build-onemkl/qwen-tts"
test -x "$BENCH_ROOT/build-blis/qwen-tts"
```

Build the BLIS CLI in a clean tree. With the Ubuntu package above, the
explicit include path is required because `blis.pc` is absent:

```bash
cmake -S . -B "$BENCH_ROOT/build-blis" \
  -DCMAKE_BUILD_TYPE=Release \
  -DSURA_ENABLE_BLAS=ON \
  -DGGML_BLAS_VENDOR=FLAME \
  -DBLAS_INCLUDE_DIRS=/usr/include/x86_64-linux-gnu/blis-pthread
cmake --build "$BENCH_ROOT/build-blis" --target qwen-tts --parallel 6
```

## Run one C++ streaming benchmark

`streaming-benchmark.py` runs a single CLI configuration several times. Every
run starts a new process, writes a WAV file and diagnostic log, and prints
first-audio time, total wall time, generated audio duration, RTF, process CPU
average, peak RSS, and codec queue statistics when available.

```bash
python3 tools/streaming-benchmark.py \
  --cli "$BENCH_ROOT/build-cpu/qwen-tts" \
  --model "$TALKER" \
  --codec "$CODEC" \
  --ref-wav "$REF_WAV" \
  --text "Hello there. This is a short streaming benchmark." \
  --seed 41 \
  --threads 3 \
  --codec-threads 3 \
  --stream-frames 4 \
  --backend cpu \
  --repetitions 3 \
  --output-dir "$BENCH_ROOT/benchmarks/work/manual-cpu-3x3"
```

Supported stream widths are `1`, `2`, `4`, and `8`. Supported explicit
backend selectors are `cpu`, `blas`, `mkl`, and `blis`; the selected backend
must exist in the supplied executable, and `mkl`/`blis` additionally verify
the linked BLAS vendor. Leave out `--backend` to use the executable's default.
`--threads` controls talker workers and `--codec-threads` controls
codec workers. Both default to zero (engine default) when omitted.

To measure the serialized codec path with a CPU executable, add
`--synchronous-codec`:

```bash
python3 tools/streaming-benchmark.py \
  --cli "$BENCH_ROOT/build-cpu/qwen-tts" \
  --model "$TALKER" --codec "$CODEC" --ref-wav "$REF_WAV" \
  --text "Hello there. This is a short streaming benchmark." \
  --seed 41 --threads 3 --codec-threads 3 --stream-frames 4 \
  --backend cpu --synchronous-codec --repetitions 3 \
  --output-dir "$BENCH_ROOT/benchmarks/work/manual-cpu-serialized-3x3"
```

Choose a new output directory for each independent experiment. The individual
driver names WAVs `stream-<width>-run-<number>.wav` and writes the matching
`.log` beside each WAV. It does not overwrite existing WAV paths safely; use a
fresh directory or review and move old results yourself.
After each streamed run, the driver replaces the open-ended RIFF/data length
markers with the completed file sizes so media players can seek and report the
actual duration correctly.

## Run the C++ backend matrix

`run-cpp-backend-matrix.py` runs exactly one selected backend and execution
mode. A backend is the math implementation (`cpu`, `openblas`, `onemkl`, or
`blis`); execution mode is either `overlap` or `serialized`. These are separate
choices, not separate backends. You must pass `--backend`, so a command cannot
accidentally rerun every backend. The default mode is `overlap`.

```bash
python3 tools/run-cpp-backend-matrix.py \
  --backend blis \
  --mode overlap \
  --blis-cli "$BENCH_ROOT/build-blis/qwen-tts" \
  --model "$TALKER" \
  --codec "$CODEC" \
  --ref-wav "$REF_WAV" \
  --text-file "$TEXT_FILE" \
  --output-dir "$BENCH_ROOT/benchmarks/work/backend-matrix" \
  --repetitions 3 \
  --stream-frames 4 \
  --thread-counts 3 6
```

For OpenBLAS, the matrix sets `OPENBLAS_NUM_THREADS=1`. It resumes
based on the count of existing per-run log files in each configuration
directory. For a clean experiment, choose a new `--output-dir`; for a resumed
experiment, use its original output directory and the same settings. Avoid
mixing unrelated runs in one directory because the resume logic counts logs,
not whether their settings match.

Select another single backend by changing `--backend` and providing only its
matching CLI option:

```bash
# Only OpenBLAS overlap:
python3 tools/run-cpp-backend-matrix.py --backend openblas --mode overlap \
  --openblas-cli "$BENCH_ROOT/build-openblas/qwen-tts" \
  --model "$TALKER" --codec "$CODEC" --ref-wav "$REF_WAV" \
  --text-file "$TEXT_FILE" --output-dir "$BENCH_ROOT/benchmarks/work/openblas" \
  --repetitions 3 --stream-frames 4 --thread-counts 3 6

# Only serialized CPU runs:
python3 tools/run-cpp-backend-matrix.py --backend cpu --mode serialized \
  --cpu-cli "$BENCH_ROOT/build-cpu/qwen-tts" \
  --model "$TALKER" --codec "$CODEC" --ref-wav "$REF_WAV" \
  --text-file "$TEXT_FILE" --output-dir "$BENCH_ROOT/benchmarks/work/cpu-serialized" \
  --repetitions 3 --stream-frames 4 --thread-counts 3 6

# Only BLIS serialized at 3+3 workers:
python3 tools/run-cpp-backend-matrix.py --backend blis --mode serialized \
  --blis-cli "$BENCH_ROOT/build-blis/qwen-tts" \
  --model "$TALKER" --codec "$CODEC" --ref-wav "$REF_WAV" \
  --text-file "$TEXT_FILE" --output-dir "$BENCH_ROOT/benchmarks/work/blis-serialized" \
  --repetitions 3 --stream-frames 4 --thread-counts 3
```

Use `--backend onemkl` with `--onemkl-cli` for oneMKL, or `--backend blis`
with `--blis-cli` for BLIS. `--mode serialized` disables codec overlap for the
selected math backend; it does not change the math library. Do not rerun
completed backend cases unless their inputs, build, or measurement method has
intentionally changed.

The matrix output is grouped as follows:

```text
benchmarks/work/backend-matrix/
  cpp-blis-overlap/...
```

The six-core test host used for the checked-in report was oversubscribed by
6+6 worker configurations. Start with worker totals at or below the number of
physical cores available to the process, then include higher counts only when
you specifically want to measure oversubscription.

## Run the existing Sura Python comparison

`python-sura-benchmark.py` invokes an installed Sura CLI as a subprocess. It
does not import the parent Sura package into the C++ server. This is an
optional cross-project comparison and requires a Sura environment and TOML
configuration that already point at compatible model and persona assets.

```bash
python3 tools/python-sura-benchmark.py \
  --sura /path/to/sura-venv/bin/sura \
  --config /path/to/sura-config.toml \
  --text "$TEXT_FILE" \
  --output "$BENCH_ROOT/benchmarks/work/python-sura/long-text.wav" \
  --threads 4 \
  --codec-threads 6 \
  --stream-frames 4 \
  --persona-id default \
  --emotion-id neutral
```

The output WAV and matching log are created at the requested path. The script
refuses to overwrite an existing output WAV. It prints a JSON result with
audio duration, first-audio latency, end-to-end wall time and RTF, process CPU
average, peak RSS, WAV path, and log path. Its RTF includes process/model and
voice setup, so it has a wider timing scope than the C++ engine RTF; document
that difference when comparing results.

## Reading the measurements

- **First audio** is measured from process launch until the first audio bytes
  are observed. It includes startup and model loading in these scripts.
- **Wall time** is the whole benchmark subprocess duration.
- **RTF** is synthesis time divided by generated audio duration. In the C++
  driver it is parsed from the engine log and normally excludes startup; the
  Python comparison reports end-to-end RTF.
- **Process CPU average** is child CPU time divided by wall time. `100%` means
  one logical CPU was fully used on average.
- **Peak RSS** is the process high-water resident memory reported by the
  operating system. On Linux, the scripts report it in KiB or GiB as labeled.
- Each run uses a separate process, so model initialization repeats for every
  repetition. Use the same input, model files, worker settings, and stream
  width when comparing paths.

For interpretation of the current repeated matrix and links to its generated
audio, see [`docs/backend-benchmarks.md`](../docs/backend-benchmarks.md).
After updating benchmark tables, regenerate their browser-sortable view with:

```bash
python3 tools/render-sortable-benchmarks.py
```

The VS Code Markdown preview displays static Markdown tables. To use sortable
headers, serve the HTML report from the project root and open it in a browser:

```bash
python3 -m http.server 8765 --directory docs
```

Open `http://localhost:8765/backend-benchmarks-sortable.html` while that
command is running.

## Realtime regression probe

Use the [native setup](../docs/build-and-packaging.md) and a private ready
listener with only the licensed default persona for comparisons. For the
maintenance sample on a machine where CPUs 0 through 5 are six distinct
physical cores, start the Release preset binary in a clean environment.

```sh
taskset -c 0-5 build/release/sura-server --models-dir models \
  --personas-dir personas --backend cpu --execution-mode overlap \
  --threads 4 --codec-threads 2 --stream-frames 8 --host 127.0.0.1 --port 1129
```

Adapt the affinity mask to the allowed physical cores. Use a separate,
default-only persona directory if the checkout contains other voices.
In a second terminal run

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 --only-realtime
```

Choose one `--only-*` check per invocation, including `--only-cancel-after-audio`.

Pass `--pid` with the local server PID to include Linux VmHWM in KiB.
This is the lifetime resident high-water mark, including model startup.
Start a fresh process for each comparison. The [small client example](websocket-acceptance.py)
is the `realtime_sample` function. It uses three fresh connections in
sequence, one turn each, and validates framing, IDs, PCM lengths and sequence.
Each timer starts immediately before sending start and stops at turn_complete.
First audio excludes handshake, model load and playback. RTF is elapsed
seconds divided by emitted seconds at 24 kHz. Throughput divides three turns
by their summed active time in minutes. This probe uses synthetic text,
retains no audio and prints JSON. It never schedules a backend matrix.

Record the build, selected CPU set, model pair, backend, execution mode and
queue limits with the results. Compare the same input and report sample
counts because output length varies. For cancellation, concurrency and
disconnects run the full acceptance command separately.

## Portable benchmark artifacts

See the [benchmark catalog](../benchmarks/README.md) for source summaries and
the local bundle structure. Existing reports retain their original
measurements. The archived runs were copied without rerunning inference.
Original output directories are preserved.

```sh
python3 tools/benchmark-bundle.py verify benchmarks/runs/compiler-overlap-2026-12-21
python3 tools/benchmark-bundle.py export benchmarks/runs/compiler-overlap-2026-12-21 \
  --archive benchmarks/archives/compiler-overlap-2026-12-21.zip
python3 tests/test-benchmark-bundle.py
```

A clean source checkout has summaries and manifests. Export requires the
local report and inventoried artifacts. Archive creation refuses overwrites.
Nothing is uploaded. Review audio provenance before publishing.
New benchmark commands should write under `benchmarks/work/<run-id>/`.
Keep regular playback and other development output under `outputs/`.

## Export a native source preview

```sh
python3 tools/source-archive.py --ref HEAD --output build/dist/sura-server-source.tar.gz
```

This exports a committed C++ revision and verifies its licenses and contents.
It does not include pending edits and does not upload anything. See the
[first-release procedure](../docs/first-release.md) for extracted-build checks
and publication boundaries.

## Linux first-run launcher

After building the ordinary Release executable, run

```sh
./tools/linux-launcher.sh --models-dir "$HOME/models" \
  --personas-dir "$HOME/personas" --seed 42
python3 tests/test-linux-launcher.py
```

The launcher also works in its staged binary-package layout. See
[Linux configuration](../docs/linux-launcher.md) for default directories,
environment precedence and unattended operation. The versioned binary release
workflow has published the Yalda prerelease and the current regular release,
`v0.1.2`, in tar.gz and Debian package formats.

## Install a Linux user command

```sh
./tools/install-linux.sh --build-dir build/release
sura-server --download-models
sura-server --clear-cache
sura-server --reset-config
sura-server --fresh-start --setup-only
sura-server --uninstall
sura-server --uninstall --remove-models --remove-personas
python3 tests/test-linux-install.py
```

The download command is explicit and can transfer about 843 MiB. Installation
itself is offline and installs the bundled default persona without replacing
existing recordings. The source-build installer copies project ggml libraries;
other native runtime libraries must already be installed. The release archive
also bundles Boost JSON and OpenMP. Both rely on the host glibc and standard
C/C++ runtime. See the [full Linux guide](../docs/linux-launcher.md) for PATH
handling, overrides and maintenance limits.

Uninstall removes the program, saved setup, conditioning cache, and the
installer's marked PATH block. Model and persona folders are kept unless the
matching `--remove-*` flag is supplied. Optional asset deletion asks for
confirmation; `--yes` is for explicit unattended removal.

## Package a Linux release

On Ubuntu 24.04 x86_64, after building the matching Release executable:

```sh
cmake --preset release-gcc
cmake --build --preset release-gcc
ctest --preset release-gcc --output-on-failure
tools/package-linux-release.sh --version v0.2.0 \
  --build-dir build/release-gcc
cmake --preset release-openblas
cmake --build --preset release-openblas
ctest --preset release-openblas --output-on-failure
tools/package-linux-release.sh --version v0.2.0 --backend openblas \
  --build-dir build/release-openblas
```

The packager creates a versioned `.tar.gz` and `.deb`, each with a SHA-256
sidecar under `build/dist/`. The OpenBLAS tar archive bundles its BLAS runtime;
the OpenBLAS `.deb` depends on Ubuntu's `libopenblas0-pthread`. The packager
bundles other non-glibc runtime libraries and their package copyright notices,
then verifies dependencies, launcher startup, installer behavior and offline
default-persona provisioning. The archive targets Ubuntu 24.04 x86_64 and
glibc 2.39 or newer. Debian packages conflict so one variant owns
`/usr/bin/sura-server`; remove with `sudo apt remove sura-server` or
`sudo apt remove sura-server-openblas`, as installed. Model weights are
excluded. The GitHub
workflow invokes this tool for reviewed `v*` tags and publishes only after all
required CI jobs pass. See the [first-release guide](../docs/first-release.md).

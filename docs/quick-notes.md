# Sura Server quick notes

This is a growing, beginner-friendly guide to the project and the work verified
so far. The project [`README.md`](../README.md) remains authoritative for
requirements, architecture decisions, and acceptance criteria. Build mechanics
are explained in [`build-and-packaging.md`](build-and-packaging.md).

## The project in one minute

`sura-server` is planned as a separate C++ service that generates speech with
Qwen3-TTS. The existing Sura client will send text and turn controls to it and
receive audio. The server will own the Qwen model, voice conditioning,
inference, and its private connection protocol. Sura will own host-specific
tasks such as playback, saving, and forwarding audio.

The main reason for moving this work from the earlier Python/NumPy-based
runtime to C++ is an efficient, self-contained native inference service. The
Qwen engine already performs inference in C++; the server should call that
native API directly, without adding Python or NumPy to its runtime. C++ alone
does not guarantee better performance, so we measure latency, real-time factor,
throughput, and memory on identified hardware and optimize measured bottlenecks.

The intended dependency chain is:

```text
Sura client
    │ sends text and turn controls; receives audio
    ▼
sura-server (planned C++ service)
    │ loads models, selects persona, manages turns
    ▼
qwentts.cpp (C++ Qwen3-TTS inference engine)
    │ uses CPU tensor operations
    ▼
ggml CPU libraries
    │ read model weights and persona audio
    ▼
GGUF model pair + persona WAV
```

Docker packaging comes after the local executable and its behavior have been
built and tested. The eventual container should include the server executable
and required runtime libraries, so it can run without source code or a compiler.

## What is in place

- The `qwentts.cpp` and `ggml` CPU source snapshots are vendored under
  `third_party/`; their recorded revisions and licenses are documented in the
  project README and component READMEs.
- The `ggml` CPU libraries compile with the tests and examples disabled because
  those directories are omitted from this trimmed source snapshot.
- The `qwentts.cpp` targets `qwen-core`, `qwen-tts`, and `test-abi-c` compile
  against the vendored `ggml/` source. The build outputs were kept under `/tmp`,
  outside the source tree.
- A local synthesis smoke run loaded the Qwen3-TTS Base talker and 12 Hz codec,
  used the licensed `default/neutral.wav` persona, and wrote a valid WAV file.
- The native runtime core and its public header are implemented. The WebSocket
  service and process entry point are still pending; Dockerfile and Compose
  remain placeholders.

The local model and persona directories are supplied through workspace symlinks.
They are development inputs, not files to copy into the source archive or commit
as build outputs. The README defines the intended container asset paths and
persistent storage behavior.

## What an audio frame means

The Qwen 12 Hz tokenizer used by this project generates speech in small model
time steps called **frames**. The runtime reports a hop of 1,920 audio samples
at 24,000 samples per second:

```text
1,920 samples ÷ 24,000 samples/second = 0.08 seconds per frame
1 second ÷ 0.08 seconds per frame = 12.5 frames per second
```

A frame is an internal unit the model uses to build speech. It is not a word,
and it is not necessarily a separately playable audio chunk. The codec decodes
the generated frames into ordinary audio samples. In the smoke run, 41 frames
represented about 3.28 seconds of audio:

```text
41 frames × 0.08 seconds/frame = 3.28 seconds
```

## Understanding the smoke-run timing

Real-time factor (RTF) compares the time spent generating audio with the
duration of the generated audio. An RTF of 1.0 takes about as long to generate
as the audio lasts. Below 1.0 is faster than playback time; above 1.0 is
slower.

The local smoke run reported:

- **Generated audio:** 3.28 seconds, 41 frames, mono 24 kHz, 16-bit PCM WAV.
- **Total generation:** about 4.44 seconds.
- **RTF:** about 1.355, meaning generation took about 1.355 times the audio's
  playback duration on that machine.
- **Time to first frame codes:** about 147 ms, measured by the engine from
  synthesis start until the first acoustic code frame was ready. This is not
  time to decoded audio: in buffered CLI mode, codec decoding happens later.
  A future server should measure TTFA at the first audio callback (and can
  separately report first codes, queue wait, and transport time).
- **Average autoregressive work:** about 54 ms per generated frame in the
  engine's report. This is inference timing, not the 80 ms of audio represented
  by each frame.

A second local run used a longer input and produced a separate measurement:

- **Generated audio:** 5.76 seconds, 72 frames, mono 24 kHz, 16-bit PCM WAV.
- **Engine generation:** 7.69 seconds; **RTF:** 1.335.
- **First frame codes:** 148.4 ms; autoregressive work averaged 54.73 ms per
  frame. This engine metric does not include buffered codec decoding.
- **CPU setting:** six ggml worker threads; process-level `/usr/bin/time`
  reported 527% average CPU utilization over the whole command.
- **Peak process RSS:** 3,088,988 KiB (about 2.95 GiB), including model loading,
  reference conditioning, inference, and output writing. This is a whole-process
  peak, not an isolated measurement of inference-only memory.
- **Wall time:** 9.18 seconds for the complete CLI process, which includes
  startup/model loading and is therefore longer than the engine's 7.69-second
  synthesis timing.

Output: `/tmp/sura-server-native-smoke-2.wav`. It was identified as a valid
RIFF/WAVE, mono, 24 kHz, 16-bit PCM file. This was generated with the available
0.6B Base GGUF pair and licensed default neutral reference. The exact local
command and process log were kept in `/tmp`; the generated recording is not
part of the source tree.

These are measurements from one local CPU run, not a performance promise or a
comparison against the former Sura runtime. Compare runs only when hardware,
CPU limits, model files, persona, input text, and build settings are recorded
and held consistent. The observability requirements for the future server are
in the README.

## Why stream audio in chunks?

The engine can invoke an audio callback while speech is being generated. This
lets a future server begin sending audio before the whole utterance is complete.
The callback's chunks are decoded PCM audio; they are distinct from the model's
internal generation frames. Streaming can improve perceived responsiveness,
but it does not make CPU inference finish sooner. Chunk lifetime, ordering,
backpressure, and cancellation must be handled correctly by the server.

## What comes next

The next implementation work is a local C++ `sura-server` executable around
the verified engine API. It should load the model once, use the configured
persona, expose a small testable turn path, and report useful performance and
error information. Then implement bounded turn management and streaming before
the network protocol. Docker is the final packaging phase after local behavior
is tested. See the README's implementation phases for the complete plan.

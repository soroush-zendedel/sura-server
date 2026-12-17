# CPU inference architecture notes for `sura-server`

This document keeps the useful model and inference-pipeline context for the
vendored `qwentts.cpp` CPU source and explains how it serves the standalone
`sura-server` project. GPU backend build and deployment information is outside
this project scope.

The project-level architecture, protocol, turn guarantees, model/persona
storage, implementation phases, and acceptance criteria are defined in
[`sura-server/README.md`](../../../README.md). This file is a focused technical
reference for the inference engine.

## Model and files

Qwen3-TTS 12 Hz generates speech with a Talker language model and a Code
Predictor. The Talker emits a semantic audio code; the predictor expands it
into the acoustic code groups for each audio frame. The tokenizer/codec turns
those codes into 24 kHz mono audio.

The runtime loads two GGUF files together:

- a **talker GGUF**, containing the Talker and Code Predictor weights and
  model-specific metadata;
- a **tokenizer/codec GGUF**, containing the audio tokenizer/decoder weights
  and codec metadata.

Sura currently targets the 0.6B Base talker and its compatible 12 Hz codec
file. Other model sizes or modes require explicit compatibility and quality
verification before becoming supported by `sura-server`.

Important runtime properties for the current target include:

- 12.5 audio frames per second;
- 1,920-sample hop length;
- 24,000 Hz mono waveform output;
- Base model speaker encoder for reference voice conditioning;
- semantic and acoustic codebooks represented in the GGUF metadata.

The complete tensor and metadata layout is defined by the pinned engine and
model files; the server should validate files through the engine rather than
duplicate model parsing rules.

## Inference pipeline

At a high level, synthesis proceeds as follows:

1. Normalize input text, language, and voice/reference parameters.
2. Encode text and any reference conditioning into the Talker prompt.
3. Run autoregressive Talker inference with its key/value cache.
4. Expand semantic codes with the Code Predictor.
5. Decode code frames incrementally through the tokenizer/codec.
6. Deliver generated audio frames through the engine callback to the server.

The server should preserve incremental delivery. Its WebSocket layer owns turn
IDs and network framing; `qwentts.cpp` owns model inference and callback frame
production. Do not make a network request hold native pointers beyond their
documented callback lifetime.

## Voice conditioning

For Base voice cloning, a reference recording is converted to mono 24 kHz audio
before native speaker/reference extraction. Optional matching reference text
enables the reference-text conditioning path. Extracted speaker and RVQ data
can be persisted and reloaded to avoid repeating the expensive extraction.

The `sura-server` implementation must define its cache key and invalidation
rules. At minimum, cached data must be invalidated when the source WAV, model
files, native engine revision/ABI, codebook layout, or cache format changes.
Writes should be atomic so an interrupted extraction cannot leave a valid-looking
partial cache pair.

Personas and emotion IDs are Sura-level selections that resolve to configured
reference recordings. A missing profile for a known persona falls back to the
configured default persona's neutral WAV. The tested Base runtime does not
provide the instruction channel needed for catalog-driven audible emotion
control; do not imply otherwise.

## Streaming and cancellation boundary

The public engine API provides synthesis and streaming callback functionality.
The exact callback threading, output-buffer lifetime, and cancellation
semantics must be confirmed against the pinned revision before integration.

The server must keep network handling responsive while native inference runs.
Associate callback audio with the owning turn and apply bounded output
backpressure. On cancellation, stop forwarding the turn's frames and discard
its queued text/output. If native inference cannot be interrupted in progress,
wait for the active call to return, discard its result, and only then
acknowledge cancellation. The server must never promise immediate CPU
interruption without verified API support.

## CPU build integration

The vendored engine CMake configuration is scoped to the CPU backend for this
project. The `ggml` source is vendored at the revision recorded by the engine's
dependency metadata. Pin and record both revisions together. A future
top-level `sura-server` build should link
only the required core/API targets and avoid unrelated upstream tools.

The matching `ggml` CPU source is now present. Do not mark the server build
complete until CMake configuration, CPU compilation, and a real model smoke
succeed.

## Runtime verification targets

- load the supported talker/codec pair on CPU;
- extract and reuse one configured persona reference;
- stream multiple audio frames with correct rate/channel/encoding metadata;
- test callback buffer handling and backpressure;
- cancel during queued input and during an active native synthesis call;
- verify no frames for a cancelled turn after the documented acknowledgement;
- confirm a subsequent turn works after completion or cancellation.

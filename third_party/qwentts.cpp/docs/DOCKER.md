# Docker integration notes for `sura-server`

This document describes how the vendored CPU inference engine is intended to
fit into the standalone `sura-server` Docker project. It does not describe or
publish a separate upstream `qwentts.cpp` image. The service, image, protocol,
and Compose deployment are planned and are not implemented yet.

The authoritative project design is [`sura-server/README.md`](../../../README.md).

## Container responsibilities

The future `sura-server` image will contain:

- the C++ `sura-server` WebSocket executable;
- the CPU-only `qwentts.cpp` inference library and required `ggml` CPU source;
- default `/app/models` and `/app/personas` directories, with only approved
  distributable assets bundled;
- a small explicit model-download operation, added only after its model
  repository, revision, filenames, and validation rules are pinned.

The container loads a compatible model at startup when one is present. If no
model is present, it reports that it is not ready and explains how to add or
download one. It must not download large model weights as an unannounced side
effect of normal startup.

## Compose deployment target

The intended local deployment has separate `sura` and `sura-server` services
on a private Docker network. Only ports needed by the host-facing `sura`
client are published. The inference WebSocket port is private to the Compose
network by default; `sura` connects to the service name and configured port.

The deployment uses named volumes mounted at `/app/models` and
`/app/personas`, plus persistent voice-conditioning cache storage if the
implementation needs it. On first creation, Docker can initialize an empty
named volume from files already present at the image mount point. Verify this
behavior with the final image and Compose configuration. Users may choose bind
mounts for direct host access, but they are not required for the default
workflow.

Compose should set configurable CPU and memory limits and a readiness health
check. Readiness becomes successful only after model initialization and
inference setup complete. A missing model, invalid model, or invalid persona
must produce a clear diagnostic and unhealthy/not-ready state.

Unauthenticated inference access is acceptable only inside the private trusted
Docker network. Do not publish the inference port externally by default.

## Model and persona assets

The supported talker GGUF and 12 Hz tokenizer/codec GGUF are separate files.
The server validates their existence and compatibility before becoming ready.
Model downloads, if offered, go to the persistent models volume and use a
pinned Hugging Face repository/revision and explicit filenames. A partially
downloaded file must not be mistaken for a ready model.

Persona WAVs and optional transcript files live under `/app/personas`. The
server must preserve mono conversion, 24 kHz resampling, reference transcript
handling, persona selection, neutral fallback, and persistent extracted voice
conditioning described in the parent project README. Personal recordings must
not be baked into public images.

## Build image

Build the native engine in a reproducible CPU-only stage from the vendored,
revision-recorded source and its matching vendored `ggml` CPU dependency.
The server image should include only runtime libraries and the server binary;
compilers and build tooling stay in the build stage.

Do not use the removed upstream multi-backend Dockerfile or publish upstream
engine images as the `sura-server` deployment. The top-level `sura-server`
Dockerfile and Compose file are currently placeholders; replace them only when
the C++ executable, API, model setup, and health check are implemented.

## Deployment acceptance checks

- fresh volumes expose bundled approved defaults;
- user model download or placement persists after container replacement;
- persona additions and voice cache persist as designed;
- model absence/failure does not report healthy readiness;
- inference port is not published to the host in the default Compose file;
- the client connects over the private network without service discovery;
- configured CPU and memory constraints apply to inference;
- stop, disconnect, restart, and repeated-turn behavior match the project
  protocol and cancellation guarantee.

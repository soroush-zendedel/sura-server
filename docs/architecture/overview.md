# Following a synthesis turn

The [README](../../README.md) defines requirements. This guide maps current
implementation paths to the [wire contract](../websocket-protocol.md) and
[source files](../../src/README.md). Start with a breakpoint in
`Session::handle_json` for unexpected protocol behavior.

## Startup and readiness

```mermaid
flowchart TD
    A[Parse CLI, environment and file] --> B{Configuration valid?}
    B -->|No| C[Exit with startup error]
    B -->|Yes| D[Resolve model pair and discover profiles]
    D --> E[Initialize NativeRuntime]
    E --> F[Load or extract voice conditioning]
    F --> G[Ready listener]
    D -->|Asset failure| H[Listener reports not_ready]
    E -->|Model failure| H
    F -->|Extraction failure| H
    G --> I[HTTP requests and WebSocket upgrades]
    H --> I
```

[Startup](../../src/server/startup.cpp) completes the model attempt before
listening. A missing model can therefore coexist with successful liveness.
A bind failure is fatal. See the [interface](../interface-reference.md)
for option precedence, default discovery and the two health routes.

## Who owns what

```mermaid
flowchart LR
    Client -->|JSON controls| Strand[Session strand]
    Strand --> Core[ProtocolCore]
    Core --> Gate[Shared admission gate]
    Strand -->|Ordered inputs| Queue[TurnWork]
    Queue --> Worker[One turn worker]
    Worker --> Runtime[NativeRuntime]
    Runtime --> Qwen[Vendored qwentts.cpp]
    Qwen -->|PCM callback| Frame[Owned binary frame]
    Frame -->|Reserve bytes and post| Strand
    Strand -->|One write at a time| Client
    Refresh[Cache refresh] --> Gate
```

Two I/O threads run the context. A strand serializes handlers for each
session. The [core](../../src/protocol_core.cpp) accounts for accepted text
and cumulative limits. The strand transfers chunks into the worker queue,
which has separate byte accounting. Hold the task mutex while changing
ordered inputs, counters and the end marker. The worker releases that mutex
before synthesis. The callback must finish reading borrowed samples before
returning. It encodes them into frames that can outlive the native call.

## Normal completion

```mermaid
sequenceDiagram
    participant C as Client
    participant S as Session strand
    participant W as Turn worker
    C->>S: Upgrade with sura.tts.v1
    S-->>C: ready
    C->>S: start with a fresh ID
    S-->>C: turn_accepted
    C->>S: text, then end
    S->>W: Wake worker with ordered input
    W->>W: Flush pending segment
    opt Dialogue delivery
        W-->>S: segment_ready before segment frames
    end
    W-->>S: Owned frames
    S-->>C: Sequenced binary audio
    W-->>S: Worker finished
    S-->>C: turn_complete
```

The [worker](../../src/server/turn_executor.cpp) splits paragraphs on blank
lines. Profile changes and silence flush pending text first. In dialogue mode
the worker holds a bounded segment and reserves its output before posting it.
Realtime mode reserves each frame as it arrives. Queue accounting includes
the header and ID. Check both the per-segment cap and per-session output
limit when investigating `output_backpressure`. A terminal event on the
socket does not imply host playback has drained.

## Cancellation and disconnects

```mermaid
stateDiagram-v2
    [*] --> active: admitted
    active --> input_ended: end
    input_ended --> completed: drained and worker finished
    active --> cancel_pending: cancel
    input_ended --> cancel_pending: cancel
    cancel_pending --> cancelled: worker done and output fenced
    active --> failed: error or disconnect
    input_ended --> failed: error or disconnect
    cancel_pending --> failed: disconnect
```

The strand signals the task and wakes the worker. Follow
[worker_finished and maybe_finish_cancel](../../src/server/websocket_session.cpp)
to see the join, queue removal and outstanding write check. An in-flight
write still owns its buffer. Acknowledge only after it finishes and queued
audio can no longer be sent. A disconnected peer receives no acknowledgement.
The worker completion path releases admission. The [engine notes](../qwentts-capabilities.md)
describe the limits of native interruption.

## Persona lifetime

Startup validates the catalog and WAVs. The cache key combines reference
content and file identity, model signatures, engine version and codebook
count. Missing or invalid entries trigger extraction. A startup cache write
failure can leave valid conditioning resident. During refresh the maintenance
gate excludes turns. [Refresh](../../src/persona/refresh.cpp) constructs a new
map before swapping it under the assets mutex. Turns keep shared references
to their selected profiles. Cache progress and debug snapshots each use a
separate mutex. Never log the prompt or raw audio to diagnose lock ordering.

# Real-time playback buffering issue

## Purpose

This document describes the audio continuity problem observed while playing
`/v1/tts` output on the client. It is an engineering problem statement for
design and investigation, not a claim that the current player provides
continuous playback or a selected implementation design. Product requirements
remain authoritative in the [main README](../README.md); the existing audio
wire format is described in the [WebSocket protocol guide](websocket-protocol.md).

## User-visible symptom

During a live synthesis turn, the client receives PCM audio in chunks and
plays those chunks. There are audible gaps between chunks. Increasing the
client's initial/rebuffer target makes the gaps occur later, but does not
remove them. The playback position consequently falls behind the point in the
turn that the server is currently generating.

This is a user-reported live observation. It has not yet been characterized
with captured frame-arrival timestamps, playback underrun timestamps, or a
repeatable comparison of server generation rate against audio duration.

## Current data path

```text
text/control messages
        │
        ▼
sura-server: native inference produces PCM frames over time
        │ WebSocket /v1/tts, turn-associated SURA binary frames
        ▼
client: receive frames ──► bounded PCM buffer ──► audio device
```

The current audio format is mono, 24 kHz, signed 16-bit PCM. The server emits
frames when native generation makes them available. The client must preserve
frame sequence and write samples to the audio device at the device's sample
rate. The output device consumes audio continuously whether or not the next
server frame has arrived.

## Engineering problem

The producer (server inference) and consumer (audio device) do not necessarily
run at the same rate. Let `P(t)` be cumulative audio seconds produced by time
`t`, and `C(t)` be cumulative audio seconds consumed by playback. The playable
queue is approximately `P(t) - C(t)` seconds, subject to framing and device
buffers.

- If production is faster on average but bursty, a client jitter buffer can
  absorb short-term variation. The target delay can be adapted from observed
  arrival variation and underruns.
- If production is slower on average, the queue eventually empties. Any finite
  buffer only postpones that point. A larger buffer trades longer initial
  delay and greater lag for fewer early underruns; it cannot create audio the
  server has not generated.
- If the producer and consumer rates are close, small rate differences can
  make queue depth drift over a long turn. An adaptive buffer needs to detect
  this drift separately from short bursts.

The reported behavior—gaps still occurring, but later after increasing the
buffer—is consistent with accumulating a larger reserve before playback. It
does not by itself establish whether the dominant cause is sustained
generation throughput, occasional long inference stalls, the client receive
loop, or audio-device scheduling. Those causes need to be measured separately.

## Why the current adaptive target is insufficient

The current client starts with a small PCM reserve and raises the target after
an underrun, up to a fixed maximum. This is a reactive rebuffering policy. It
can hide later bursts by accumulating more audio before playback resumes, but
it does not alter inference speed or consume audio more slowly. If average
production is below real-time, each resume can only spend the reserve again.
Repeatedly increasing the target also moves playback farther behind the live
generation point and eventually reaches the configured cap.

The client must distinguish two uses of buffering:

1. **Jitter absorption:** smooth short, irregular gaps while long-term
   production is fast enough to refill the queue.
2. **Throughput compensation:** bridge a persistent average rate deficit.
   This cannot be solved by a finite buffer alone; it requires faster
   generation, a playback policy that waits for more/all audio, or an explicit
   product tradeoff such as accepting periodic pauses.

## Questions the investigation must answer

1. What is the server's wall-clock generation time divided by generated audio
   duration for the exact live playback run? Confirm the project's RTF
   convention and avoid using “RTF” without stating the formula.
2. For every received frame, what are its sequence number, arrival timestamp,
   PCM duration, and queue depth in audio milliseconds?
3. When playback stalls, was the client PCM queue empty, was the WebSocket
   receive loop blocked, or did the audio device report an output underflow?
4. Is frame delivery bursty but faster than real-time on average, or slower
   than real-time over the full turn? Report short-window and whole-turn rates.
5. Does playback work differ between loopback and remote clients, or among
   audio devices and host APIs?
6. Are pauses caused by native generation cadence, stream-frame width, CPU
   scheduling, serialization/profile boundaries, network delivery, or the
   Python/device playback path?

## Measurements required before selecting a solution

Instrument the client without logging speech content. For each frame, record
the monotonic receive time, sequence, payload size/audio duration, current
buffered audio duration, playback start/resume time, and underrun event. At
turn end, report total generated audio duration, wall-clock turn duration,
first-frame delay, queue minimum/maximum, underrun count and duration, and
playback completion delay after the server's terminal event.

Keep user-reported listening observations separate from reproducible timing
records. Run multiple turns with the same model, text, backend, worker counts,
stream-frame setting, and playback device. Include a short-window production
rate so a good whole-turn average cannot hide long local stalls.

## Requirements for a future solution

- Preserve sequence order, sample format, and every PCM sample unless a
  reviewed product design explicitly permits a different behavior.
- Keep receive/network handling independent of blocking audio-device writes.
- Bound memory and report the bound in milliseconds of audio, not only bytes
  or frame count.
- Measure buffer occupancy and actual device underflows; do not infer playback
  continuity from successful WebSocket receipt alone.
- Adapt to short-term arrival variation without allowing unbounded growth in
  playback latency. Report startup delay and live-edge lag as well as gaps.
- Detect and clearly report sustained production slower than playback. Do not
  present a larger buffer as a throughput fix.
- Preserve cancellation and turn boundaries; audio from a cancelled turn must
  not leak into a later turn.
- Compare client-only buffering with server-side generation improvements
  using the same measurable inputs and hardware.

## Candidate solution areas to evaluate

These are investigation areas, not decisions:

- A better client playout queue with frame-arrival and device-underflow
  telemetry, adaptive startup target, and explicit rebuffer behavior.
- Server-side inference/streaming improvements if measurements show average
  audio production is too slow. Candidate parameters include backend,
  talker/codec thread allocation, stream-frame cadence, and codec/talker
  overlap; changes must retain output correctness and cancellation guarantees.
- A playback mode that waits for the full turn, or for a sufficiently large
  prefix, when uninterrupted listening matters more than staying close to the
  live generation point.
- A real-time media transport such as WebRTC if the measured problem is
  transport jitter or device playout integration. A media transport cannot
  correct a sustained inference throughput deficit by itself.

## Exit criteria for the investigation

Before choosing an implementation, produce a short measurement report that
identifies whether the limiting factor is average inference throughput,
generation burstiness, network delivery, or client/device scheduling. State
the accepted tradeoff between time to first sound, continuity, memory, and
lag. Then update the real-time playback plan with the selected design and
acceptance thresholds.

## Implemented resolution

The chosen solution adds delivery modes rather than continuing to increase
the client jitter buffer. The implemented default `dialogue` mode holds each
complete flushed text segment until its synthesis finishes, then delivers the
segment audio for playback. Explicit `realtime` mode retains the existing
chunk-as-produced behavior. This moves the primary wait from gaps within a
spoken segment to the wait before a segment is ready; it does not remove a
sustained inference throughput deficit across successive segments.

The implementation details, protocol contract, memory bounds, cancellation
behavior, and remaining acceptance checks are in
[`dialogue-delivery-mode-plan.md`](dialogue-delivery-mode-plan.md). The root
README remains authoritative for supported behavior. Model-backed protocol
checks passed; continuous playback on physical audio devices remains
environment-dependent.

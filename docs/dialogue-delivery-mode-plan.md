# Dialogue and real-time audio delivery modes

## Status and authority

**Proposed design; implementation has not started.** The current WebSocket
service streams PCM frames as native inference produces them. This plan adds a
dialogue-oriented delivery mode that holds each completed text segment until
its audio is ready, then delivers that segment for playback. Existing
incremental chunk delivery remains available as an explicit real-time mode.
Product requirements and release acceptance remain authoritative in the
[main README](../README.md); current wire framing is documented in the
[WebSocket protocol guide](websocket-protocol.md).

## Problem

The live playback gaps are a classic producer–consumer mismatch. The server
produces audio according to inference progress, while the client's audio
device consumes it at a steady sample rate. When the client consumes audio
faster than the server produces it, its playback queue empties and playback
stalls. Increasing a finite client buffer can postpone an underrun, but it
cannot fix a sustained average production-rate deficit. It also adds
listening delay and moves playback farther behind the live generation point.

The present chunk-streaming mode exposes this timing directly: every short
interval where the server has not produced the next PCM frame can become an
audible gap. The service already groups incoming text into flushed segments
before native synthesis. Those segment boundaries provide a natural unit for a
second delivery policy.

## Decision

Support two independently selectable audio delivery modes:

| Mode | Behavior | Intended use |
| --- | --- | --- |
| `dialogue` | Generate a complete flushed text segment before making that segment's audio available to the client. The client can buffer the complete segment before playback. | Default for ordinary systems where stable dialogue playback matters more than minimum first-audio latency. |
| `realtime` | Deliver PCM frames as native inference produces them, preserving the current behavior. | Explicit low-latency option for systems that can keep playback fed, and for streaming experiments. |

Dialogue mode does not make inference faster or guarantee continuous playback
between dialogue segments. It trades a longer wait before each segment starts
for a larger ready-to-play audio unit. If the next segment takes longer to
generate than the current segment takes to play, a pause can still occur at
the segment boundary. That pause is preferable to repeated gaps within a
spoken line for the intended default listening experience, but the tradeoff
must be measured and documented.

## Segment boundary

A segment is the server's existing synthesis unit: text accumulated until the
configured segmentation rule flushes it, or until a control/end boundary
requires it to flush. The current segmentation rules (paragraph by default,
sentence when configured, with the existing word-boundary handling for
oversized text) remain the source of segment boundaries. Dialogue mode must
not invent different text boundaries or merge across persona/profile changes.

For ordered profile switches, the server must finish and deliver the previous
segment under its original profile before applying the new profile to later
text. Silence controls remain ordered audio between segments. The exact
client-visible completion marker for a segment must be specified during
protocol design; clients need to know when all audio for a segment is ready,
independently of when the enclosing turn completes.

## Proposed runtime behavior

1. A turn selects one delivery mode. `dialogue` is the proposed default;
   `realtime` preserves current incremental delivery.
2. In dialogue mode, native callbacks append PCM to a bounded segment-owned
   buffer. They do not enqueue segment audio to the socket before synthesis
   for that segment has completed successfully.
3. After successful segment synthesis, enqueue its audio in sequence order and
   signal that the segment is ready. Network writes remain on the existing
   asynchronous output path.
4. The client can begin playback after receiving the complete segment, so
   client playback does not depend on frame-by-frame inference cadence inside
   that segment. The client may retain a small device-scheduling buffer, but
   the large reserve is the generated segment itself.
5. Continue processing subsequent text/segments according to the existing
   inference admission policy. Do not start overlapping synthesis merely to
   mask gaps unless a separate concurrency design is reviewed.
6. In realtime mode, retain the current callback-to-bounded-output-queue path
   and its current cancellation/output-fence guarantees.

The wire representation can continue using the existing SURA binary audio
frames and sequence numbers. Before implementation, decide how clients
distinguish segment readiness: a new control event, a segment index/marker in
audio metadata, or another versioned mechanism. Do not infer completion from
an arbitrary quiet interval. Preserve compatibility for existing clients
that do not request the new mode.

## Configuration and protocol decisions

The mode is most useful as a **per-turn choice**, so one server can support
both playback preferences. The wire field and naming remain to be finalized.
The implementation proposal is an optional delivery-mode field on `start`,
with omission selecting `dialogue`; accepted values are `dialogue` and
`realtime`. This proposal requires protocol versioning/compatibility review
before it is treated as supported behavior. If adding a per-turn field proves
incompatible with current state handling, evaluate a server startup default
plus explicit client override rather than silently changing the contract.

The server must report the default and supported modes through `/v1/info`.
The Python playback client and conversation test tools should expose a mode
option and print the selected mode. Once implemented, update the main README,
`docs/interface-reference.md`, `docs/websocket-protocol.md`, and tool usage
documentation together.

## Bounds, errors, and cancellation

Dialogue buffering moves audio accumulation from the client into the server
until a segment finishes. It therefore needs an explicit segment audio byte
or duration limit, accounting for the mono PCM16 format (48,000 bytes per
second), plus the existing per-connection output queue limit. The limit must
be large enough for supported segments but bounded under long text and slow
clients. Define whether hitting it fails the turn, rejects more text, or
switches delivery policy; do not silently drop samples.

If synthesis fails, do not release partial dialogue-mode segment audio as if
the segment were complete. Send the existing terminal error semantics and
discard the incomplete segment. On cancellation, discard audio still held for
the active segment, clear queued turn output, and preserve the existing fence
so no audio is sent after successful cancellation acknowledgement. Already
delivered segments cannot be retracted; document that cancellation stops
future delivery and fences pending output.

Backpressure must remain bounded. If a slow/disconnected client cannot accept
a completed segment, follow documented output-backpressure behavior and allow
the inference/admission state to recover. Do not block a native callback on a
socket write or let a completed segment grow without limit in memory.

## Implementation phases

1. **Protocol/core design:** settle the per-turn field, default, segment-ready
   indication, and compatibility behavior. Add the selected mode to
   transport-independent turn state where appropriate.
2. **Server buffering:** add bounded segment-owned PCM accumulation for
   dialogue mode, preserving the realtime callback path. Define ownership and
   synchronization across synthesis, cancellation, and socket output.
3. **Client playback:** make the Python client request dialogue mode by
   default, wait for a complete segment, then play it. Keep a selectable
   realtime mode. Continue reporting first sound, segment wait, queue depth,
   underruns, and end-of-turn delay.
4. **Focused checks:** verify segment/profile/silence order, sequence
   continuity, bounds, synthesis error, cancellation before and after segment
   completion, slow client, disconnect, and subsequent-turn recovery.
5. **Model-backed evaluation:** compare both modes on the same conversation,
   model/backend/thread settings, and audio device. Record first-audio delay,
   within-segment gaps, between-segment pauses, total completion time, peak
   memory, and whether playback catches up before the next segment is ready.
6. **Documentation:** update product/interface/protocol/tool docs with only
   the verified mode names, defaults, limits, and results.

## Acceptance criteria

- Omitting the mode selects dialogue delivery after the default is approved
  and implemented; explicit realtime selection retains current chunk behavior.
- In dialogue mode, no PCM for a segment is sent before that segment has
  completed synthesis successfully, and its audio is delivered in order.
- A client can identify segment completion and play the segment without
  inference-cadence gaps inside that segment on the documented test setup.
- Profile changes and silence controls retain their exact order and boundaries.
- Partial failed/cancelled segment audio is not presented as a completed
  dialogue segment; cancellation output fencing remains valid.
- Segment memory and outgoing queues have documented hard bounds, and
  overflow/backpressure recovers without unbounded growth or deadlock.
- Realtime mode's existing behavior is preserved and separately measured.
- Model-backed results report time to first sound and pauses between
  segments. Documentation does not claim that dialogue mode guarantees
  uninterrupted playback when generation is slower than playback across
  consecutive segments.

## Evaluation metrics

For each mode, capture monotonic timestamps for text flush, native segment
start/end, first/last segment frame sent, playback start/end, and turn
completion. Report:

- time from turn start and segment flush to first audible sample;
- generated audio duration and synthesis wall time per segment;
- within-segment underruns and inter-segment silence/pause duration;
- queue and segment-buffer peak bytes/audio seconds;
- end-to-end turn duration and playback completion lag;
- RTF with its formula stated explicitly.

Keep live listening feedback distinct from reproducible timing and memory
measurements.

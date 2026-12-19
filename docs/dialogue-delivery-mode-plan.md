# Dialogue and real-time audio delivery modes

## Status and authority

**Implemented locally and model-backed protocol-checked.** The WebSocket
service supports dialogue delivery by default, holding each completed text
segment until its audio is ready, and explicit realtime chunk delivery. This
document records the design, contract, and remaining acceptance limits.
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

The wire representation continues using the existing SURA binary audio frames
and sequence numbers. Clients distinguish segment readiness through the
`segment_ready` control event. It reports the audio sequence range, effective
persona/profile, and exact flushed text, so clients can associate captions or
subtitles with the corresponding audio. Do not infer completion from an
arbitrary quiet interval. Existing clients that omit a mode receive the
dialogue default and can ignore the additional event fields.

## Configuration and protocol decisions

The mode is a **per-turn choice**, so one server can support both playback
preferences. An optional `delivery_mode` field on `start` accepts `dialogue`
or `realtime`; omission selects `dialogue`. The successful `turn_accepted`
event reports the selected mode. This is implemented in protocol v1.

The server reports the default, supported modes, and `segment_ready` fields
through `/v1/info`. The Python playback and conversation test tools expose
mode selection; the playback script prints each segment's text and active
voice when it receives `segment_ready`.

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

1. **Protocol/core design:** implemented per-turn selection, default mode,
   segment-ready indication with text and effective voice metadata, and
   `/v1/info` advertisement.
2. **Server buffering:** implemented bounded segment PCM accumulation for
   dialogue mode while preserving the realtime callback path.
3. **Client playback:** `tools/realtime-playback.py` defaults to dialogue and
   exposes realtime mode, ordered voice lines, and configurable silence.
4. **Focused checks:** model-backed dialogue/realtime turns and the existing
   WebSocket acceptance suite passed. Large-segment bounds and slow-client
   behavior with large dialogue segments still need focused runtime acceptance.
5. **Model-backed evaluation:** compare both modes on the same conversation,
   model/backend/thread settings, and audio device. Record first-audio delay,
   within-segment gaps, between-segment pauses, total completion time, peak
   memory, and whether playback catches up before the next segment is ready.
6. **Documentation:** update product/interface/protocol/tool docs with only
   the verified mode names, defaults, limits, and results.

## Acceptance criteria

- Omitting the mode selects dialogue delivery; explicit realtime selection
  retains current chunk behavior.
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

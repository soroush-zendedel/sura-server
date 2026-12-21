# Audio and message synchronization

## Current shared-clock implementation

The gateway sends binary 24 kHz mono PCM blocks and caption cues on one ordered
reliable WebRTC data channel. The browser's AudioWorklet renders the PCM and
counts source samples as it consumes them. A caption cue carries the sample
offset in that same turn; the worklet reports the cue when it reaches that
sample, and the page activates the matching message when the AudioContext output
timestamp reaches the corresponding rendered frame. Inserted silence is PCM,
so it naturally advances the same sample clock. No wall-clock duration estimate
or RTP/data-channel clock mapping is needed.

The gateway permits at most 12,000 unacknowledged samples (500 ms) and waits for
worklet acknowledgements before sending more. This bounds browser-side audio
queueing and propagates backpressure to the upstream WebSocket reader. PCM is
not decoded or resampled in Python; the worklet copies mono samples to the
stereo AudioContext output.

## Long-term direction

For dynamic mixes with background music or effects, the same AudioContext is
the target render graph:

1. Speech, silence, music, and effects enter one AudioContext graph.
2. The audio renderer exposes a monotonically increasing rendered-sample clock.
3. Segment/message cues carry a target sample index on that same clock.
4. The UI changes the active message when the output device reaches the cue.

The current PCM data-channel path trades higher network bandwidth for direct
sample alignment and avoids Opus encode/decode work. Benchmark this tradeoff
before changing it. If compressed transport is needed, preserve sample-indexed
cues in the decoded AudioWorklet stream and keep queue bounds/acknowledgements.

## Acceptance checks

- Highlight transitions occur within 50 ms of audible segment boundaries in
  repeated local browser playback.
- Inter-message silence and inserted silence preserve later cue alignment.
- Backpressure stalls pause cue progression; recovery resumes at the matching
  message without skipping or advancing early.
- Background audio mixed through the same AudioContext does not change speech
  cue timing.
- Record browser/version, output device, cue error, jitter-buffer stats, and
  CPU overhead. Keep live listening reports distinct from reproducible timing
  measurements.

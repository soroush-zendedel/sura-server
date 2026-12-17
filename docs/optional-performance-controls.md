# Optional CPU streaming controls

This note records two settings available in the earlier Sura CPU runtime that
are **not implemented in the current vendored `qwentts.cpp` API or
`sura-server`**. It is a design reference only; the project README remains the
source of truth for requirements and acceptance criteria. These settings must
not be shown as supported `.env` options until their engine behavior and server
configuration are implemented and verified.

For a detailed proposal covering implementation phases, backend isolation,
bounded handoff, cancellation, and benchmark acceptance criteria, see
[`streaming-parallelism-design.md`](streaming-parallelism-design.md).

## `cpu_codec_threads`

The earlier Sura CPU runtime used this setting to give streaming codec decoding
its own worker pool. The intended behavior was to decode audio while the talker
continued generating later frames, overlapping two parts of the work.

The current engine decodes streaming codec chunks synchronously in its
generation loop. Its public initialization API has `cpu_threads` for the CPU
backend, but no separate codec thread count. Merely adding a
`cpu_codec_threads` integer to the API would not create overlap or guarantee a
performance gain.

To add this control, a developer would need to introduce a separate codec work
path and coordinate generated-code handoff, codec stream state, output ordering,
cancellation, errors, and shutdown. The implementation must avoid unsafe
concurrent use of shared ggml backend/scheduler state. It should also account
for the total physical-core budget: a talker pool and codec pool can compete
for the same cores, and the earlier 12-worker benchmark on this host was slower
than six workers.

Possible configuration semantics, if implemented:

- `0`: automatic allocation within the server's physical-core budget;
- positive value: requested maximum codec workers, validated against the
  server's CPU allocation.

The exact default and whether the setting is useful remain open until an
overlapped implementation is benchmarked.

## `cpu_stream_frames`

The earlier runtime used this setting for the steady-state number of model
frames grouped into each decoded audio callback. At 12.5 frames per second,
two frames represent about 160 ms of audio and four represent about 320 ms.
Smaller chunks can deliver updates more often, at the cost of more codec and
callback work. Larger chunks reduce callback frequency but delay later audio
updates.

The current engine instead uses a fixed streaming ramp: it emits the first
frame promptly, then grows the chunk width through 2, 4, and up to 8 frames.
The maximum 8-frame chunk represents about 640 ms. There is no public setting
to change that ramp today. The buffered-decode setting `codec_chunk_sec` is a
separate control and does not change streaming chunks.

To add `cpu_stream_frames`, a developer would need to define whether the value
replaces the ramp's maximum, the ramp itself, or only its steady-state width.
The implementation must preserve the early first chunk, per-turn ordering,
callback-buffer lifetime, end-of-turn flush, and cancellation fencing.
Supported values and default should be selected with TTFA, callback rate,
real-time factor, output correctness, and client/network behavior measurements.

## Relationship to CPU thread count

`cpu_threads` is different. The engine now accepts it through ABI v6; a
positive value selects CPU backend worker count, and zero selects automatic
physical-core/cgroup-aware detection on Linux. The server configuration that
would read an environment variable and pass this field is not implemented yet.
It does not create a codec-specific pool or alter stream chunk sizes.

## Suggested evaluation before adoption

If either optional control is implemented, compare it against the current
engine behavior using the same model pair, persona, text, seed, host, physical
CPU allocation, and memory limit. Record TTFA, total generation time, RTF,
callback intervals, peak RSS, CPU use by phase, and WAV validity. Test cancel,
disconnect, queue saturation, and slow consumers. Keep a setting only if it
produces a repeatable benefit that justifies its complexity and resource use.

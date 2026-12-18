# Optional CPU streaming controls

This note records the engine-level controls and prototype status. It does not
make them supported server `.env` settings. The project README remains the
source of truth for requirements and acceptance criteria.

For a detailed proposal covering implementation phases, backend isolation,
bounded handoff, cancellation, and benchmark acceptance criteria, see
[`streaming-parallelism-design.md`](streaming-parallelism-design.md).

## `cpu_codec_threads`

The earlier Sura CPU runtime used this setting to give streaming codec decoding
its own worker pool. The intended behavior was to decode audio while the talker
continued generating later frames, overlapping two parts of the work.

ABI v8 adds `cpu_codec_threads` and a separate codec backend. The engine now
has a bounded codec executor that owns codec operations and overlaps decode
with later talker work. When both counts are zero, talker and codec workers
split the detected process-visible physical-core/quota budget; positive
overrides may exceed it. The engine does not report or pin the chosen CPU IDs,
and the server has not yet implemented its own container-aware policy.
Real-model checks cover overlap, cancellation, backpressure, and multi-lane
retirement. Deterministic failure/shutdown injection, CPU-ID/cpuset reporting,
quota validation, and multi-request throughput remain open. This is not a
server environment setting.

## `cpu_stream_frames`

The earlier runtime used this setting for the steady-state number of model
frames grouped into each decoded audio callback. At 12.5 frames per second,
two frames represent about 160 ms of audio and four represent about 320 ms.
Smaller chunks can deliver updates more often, at the cost of more codec and
callback work. Larger chunks reduce callback frequency but delay later audio
updates.

ABI v7 adds `cpu_stream_frames` (1, 2, 4, or 8), which caps the existing ramp
without changing its early first-frame behavior. Zero retains the eight-frame
cap. The setting is exposed on the development CLI, not server configuration.
The recorded short-text width comparison did not show a repeatable winner; the
eight-frame default remains. `codec_chunk_sec` remains a separate buffered
decode control. The CLI selects CPU by default for callback streaming and BLAS
by default for buffered WAV output when BLAS is built; either can be explicitly
selected with `--backend cpu` or `--backend blas`.

## Relationship to CPU thread count

`cpu_threads` was added in ABI v6. With ABI v8, zero thread settings are
resolved together from the process-visible physical CPU budget; explicit
positive settings override that split. Server environment configuration is
not implemented. The standalone CLI backend default is mode-aware: CPU for
callback streaming and BLAS for buffered output when available.

## Remaining acceptance checks

The focused checks and comparison results are recorded in
[`streaming-parallelism-progress.md`](streaming-parallelism-progress.md).
Still open are deterministic codec/callback/shutdown failure injection,
physical CPU ID reporting and cpuset/quota runtime checks, and throughput
measurement under concurrent requests. The existing benchmarks report
startup-inclusive CPU use and first audio, so they do not replace per-stage
CPU sampling on additional hardware.

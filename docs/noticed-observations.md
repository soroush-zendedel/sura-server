# Noticed observations

This document records practical observations from development and listening
checks. These are user-reported unless a reproducible command and measurement
are explicitly included. Product requirements and supported behavior remain
authoritative in the [main README](../README.md).

## Apparent inference threads per dialogue speaker

### User-reported visual observation

During dialogue-mode monitoring, the developer noticed what looked like one
talker thread and one codec thread for a one-speaker turn, and two of each for
a two-speaker dialogue. This is a useful lead, but it is an observation by eye
and does not establish that the server guarantees one persistent talker and
codec thread per speaker.

The presentation runner records Linux thread IDs, names, and CPU use, but the
current sampler does not map a thread to a persona or dialogue line. A
controlled comparison of otherwise identical one-speaker and two-speaker
turns, with the sampled TIDs aligned to each synthesis interval, is needed to
confirm whether thread counts scale with speakers or whether the visual
monitor showed another worker-pool effect.

The generated bus-stop presentation report records the dialogue lines,
sampled thread summary, and this caveat alongside its charts.

## CPU activity while listening to generated speech

### User-reported observation

During a live listening check, CPU activity initially appeared to increase
while the Python client printed each dialogue segment. Comparing the behavior
led to the observation that the CPU was primarily busy doing the expected
Qwen inference work; the printing itself was not established as the cause of
the CPU load. No controlled CPU profile or before/after benchmark was
recorded, so this remains listening-session feedback rather than a measured
performance conclusion.

### Current client behavior

`tools/realtime-playback.py` validates each dialogue `segment_ready` event
against the submitted flushed text and its audio sequence range. By default,
it collects those results and prints them in one JSON summary after playback,
keeping terminal output out of the WebSocket receive callback. The optional
`--print-text-live` flag prints each verified segment as it arrives for
caption/debug inspection; terminal output can add work to that receive path.

The server remains CPU inference. High CPU use during a synthesis turn is
expected when the configured backend and thread counts keep the available
workers busy. Diagnose suspected playback or printing overhead by measuring
server CPU and client CPU separately under the same text, model, backend,
thread settings, playback device, and output mode. Do not infer a regression
from an informal CPU meter observation alone.

### Scope of the observation

- The observation does not establish that Python `print()` was causing audio
  gaps or a significant fraction of CPU use.
- Dialogue playback, text validation, and CPU inference occur in the same live
  session, so informal readings do not isolate their individual costs.
- If terminal output itself causes measurable receive delay, leave
  `--print-text-live` disabled; the final summary still reports verified
  text/audio associations.

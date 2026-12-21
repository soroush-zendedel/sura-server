# HTTP API and WebSocket protocol v1

This document records the implemented local service protocol. Product scope
and release acceptance remain authoritative in the [main README](../README.md).
The service is an early integration: persona audio resampling/downmixing,
Docker, and Sura-client integration remain open.

## Root API discovery and health endpoints

An HTTP `GET /` returns a JSON API index for clients that start from only the
server's base address. It links to `/v1/info`, `/v1/catalog`, `/v1/models`,
`/v1/cache/status`, `/v1/cache/refresh`, `/v1/debug`, `/health/live`,
`/health/ready`, and the WebSocket synthesis route. Unknown
paths return JSON `404`; unsupported methods on HTTP API paths return JSON
`405`.

`GET /health/live` returns `200` while the process is serving requests.
`GET /health/ready` returns `200` when the model and personas are ready, or
`503` with `model_unavailable` while the listener is alive but cannot synthesize.

`GET /v1/models` reports the active model family/variant, backend, engine
revision, and server-side model directory and selected talker/codec file paths.
`/v1/info` also reports configured model/persona asset directories. `/v1/catalog`
reports the persona directory. These paths are local to the server and are
provided for administration and diagnostics; clients must not treat them as
paths they can open from their own machine. The endpoints expose no model file
contents, recordings, or transcript text.

## HTTP self-description and catalog endpoints

`GET /v1/info` returns a live self-description on the same host and port. It
reports service readiness, current and maximum connections/inference turns,
available API paths and WebSocket subprotocol, audio/framing format, configured
limits, supported turn controls/fields, runtime backend/version/thread
settings, server-side asset paths, defaults, and cancellation behavior. Counts are snapshots taken while
the request is handled; `active_connections` includes the `/v1/info` request
itself. `Cache-Control: no-store` is set. Clients should read this
document before connecting and use the returned values instead of assuming
server defaults. The status shape includes `ready`/`not_ready` state. Asset
paths are server-local administrative information, not client-accessible paths.

`GET /v1/catalog` on the same listener returns the server's currently
loaded persona catalog and server-local persona directory as JSON. This stable address lets clients discover
approved emotion IDs and the profiles actually available for each persona
before starting a turn. It does not expose transcript contents. Responses use
`Cache-Control: no-store` so changes to persona assets are
not hidden behind a client or proxy cache.

Example `/v1/info` response:

```json
{
  "service":"sura-server",
  "protocol_version":1,
  "status":{"state":"ready","active_connections":2,"maximum_connections":32,"active_inference_turns":0,"maximum_inference_turns":1},
  "endpoints":{"discovery":{"method":"GET","path":"/"},"info":{"method":"GET","path":"/v1/info"},"catalog":{"method":"GET","path":"/v1/catalog"},"models":{"method":"GET","path":"/v1/models"},"liveness":{"method":"GET","path":"/health/live"},"readiness":{"method":"GET","path":"/health/ready"},"cache_status":{"method":"GET","path":"/v1/cache/status"},"cache_refresh":{"method":"POST","path":"/v1/cache/refresh"},"debug_stream":{"transport":"websocket","path":"/v1/debug","subprotocol":"sura.debug.v1"},"synthesis":{"transport":"websocket","path":"/v1/tts","subprotocol":"sura.tts.v1"}},
  "audio":{"sample_rate":24000,"channels":1,"encoding":"s16le","framing":"SURA","framing_version":1},
  "limits":{"max_control_message_bytes":65536,"max_turn_id_bytes":128,"max_text_chunk_bytes":16384,"max_pending_text_bytes":65536,"max_turn_text_bytes":1048576,"max_turns_per_connection":1024,"max_queued_audio_bytes_per_connection":1048576,"max_dialogue_segment_audio_bytes":1048576,"websocket_idle_timeout_seconds":300},
  "turn_options":{"controls":["start","text","profile","silence","end","cancel"],"start_fields":["turn_id","persona_id","emotion_id","delivery_mode","seed"],"default_seed":-1,"profile_fields":["turn_id","persona_id","emotion_id"],"silence_fields":["turn_id","duration_ms"],"delivery_modes":["dialogue","realtime"],"default_delivery_mode":"dialogue","max_silence_duration_ms":60000,"max_pending_ordered_control_bytes":65536,"response_events":["profile_changed","silence_inserted","segment_ready"],"segment_ready_fields":["segment_index","first_audio_sequence","next_audio_sequence","persona_id","emotion_id","text"],"missing_profile_fallback":"default_persona_neutral"},
  "capabilities":{"streaming_audio":true,"persona_selection":true,"emotion_profile_selection":true,"mid_turn_profile_switching":true,"cooperative_cancellation":true,"native_operation_interruptible":false,"cache_refresh":true,"live_debug_stream":true},
  "runtime":{"backend":"cpu","engine_version":"…","talker_threads":{"mode":"automatic"},"codec_threads":{"mode":"automatic"},"stream_frames":"engine_default"},
  "asset_paths":{"models_search_directory":"/app/models","talker_model_directory":"/app/models","codec_model_directory":"/app/models","personas_directory":"/app/personas","talker_model":"/app/models/talker.gguf","codec_model":"/app/models/codec.gguf"},
  "defaults":{"persona_id":"default","emotion_id":"neutral"},
  "cache_refresh":{"job_id":"","state":"idle","completed_profiles":0,"total_profiles":0},
  "cache_refresh_supported":true,
  "catalog_path":"/v1/catalog"
}
```

The example shows default settings; configured limits and runtime values are
reported by the running server. `native_operation_interruptible:false` means a
cancel request is acknowledged only after the current native operation returns
and its queued/in-flight audio is fenced.

## Opt-in live turn diagnostics

Connect to `ws://HOST:PORT/v1/debug` with subprotocol `sura.debug.v1` to
subscribe to live diagnostics. The server sends a `debug_status` JSON event
every 250 ms while each monitor is connected. Events include the active turn
and requested/effective persona and emotion IDs, processing phase, captured
text deltas, current segment preview, generated audio chunk/sample counts,
first-audio latency, and elapsed time. Each text delta is bounded; clients
should append it by `text_offset`. `text_capture_incomplete:true` means the
monitor connected after that turn had already received text or generated audio.

Detailed diagnostics run only while at least one debug WebSocket is connected.
The server does not write debug text or turn logs to disk. When the last monitor
disconnects, captured text and segment previews are cleared. The endpoint is
read-only; close the WebSocket to unsubscribe. Debug data contains user text
and is unauthenticated, so use it only on the default loopback listener or a
trusted private network. The native API does not expose token-by-token Qwen
logs; this stream reports server phases and observable audio generation timing
instead.

## Conditioning cache refresh

Startup eagerly prepares conditioning for every discovered WAV: it reuses
valid `.spk`/`.rvq` cache entries and extracts entries that are absent or
invalid. Requests use the resulting in-memory conditioning. To discover newly
added persona WAVs and force a fresh extraction for all profiles, send an empty
`POST /v1/cache/refresh`. The server returns `202 Accepted` with a job ID and
status path. Poll `GET /v1/cache/status` for profile progress and state (`idle`,
`running`, `completed`, or `failed`). Refresh returns `409 busy` if synthesis
or another refresh currently owns the inference gate, and `503` if the server
is not ready. While refresh runs, new synthesis starts receive `busy`. A
successful refresh replaces the in-memory persona catalog after all profile
cache entries have been regenerated. A failed refresh keeps the previous
catalog active.

```json
{
  "type":"catalog",
  "protocol_version":1,
  "ready":true,
  "default_persona_id":"default",
  "personas_directory":"/app/personas",
  "emotion_ids":["neutral","cheerful","sadness"],
  "personas":[
    {"persona_id":"default","emotion_ids":["neutral","cheerful"]},
    {"persona_id":"sura","emotion_ids":["neutral","sadness"]}
  ],
  "missing_profile_fallback":{"persona_id":"default","emotion_id":"neutral"}
}
```

Top-level `emotion_ids` come from `catalog.json`; each persona's `emotion_ids`
lists only WAV profiles discovered for that persona. Clients should use those
per-persona lists to request an available reference directly. A catalog emotion
that is valid but absent for the selected persona still resolves through the
documented default-neutral fallback. If model/persona startup failed, the
endpoint remains available with `ready:false`; clients should wait for a ready
catalog before synthesis. Other paths are not found, and non-GET requests to
`/v1/catalog` receive `405 Method Not Allowed`.

Emotion IDs select emotion-specific reference recordings; they are not direct
native instructions to Qwen. Whether the generated delivery audibly matches an
emotion label remains subject to model-backed listening acceptance.

## WebSocket connection

- WebSocket URL path: `/v1/tts`.
- Required WebSocket subprotocol: `sura.tts.v1`.
- Default listener: `127.0.0.1:1129`, so the service is local to the host by
  default. `--host 0.0.0.0` is an explicit choice and must be restricted to a
  trusted private network; this service has no authentication or TLS.
- The service accepts at most 32 simultaneous connections. New connections
  above the limit are closed.
- Queued binary audio is bounded to 1 MiB per connection by default. Configure
  the limit with `--max-audio-queue-bytes N` (`65536..67108864` bytes). The
  bound counts each SURA header and turn ID along with its PCM payload.
- Accepted TCP sockets use a 16 KiB send-buffer setting to keep kernel-side
  buffering bounded as well; operating systems may round the effective size.
- Each control message is one WebSocket text message containing a JSON object.
  The maximum WebSocket message size is 64 KiB. Binary client messages are
  rejected.
- A configured model and reference persona must load before the service is
  ready. When startup cannot load them, the listener remains available and
  reports `not_ready`; `start` requests receive `not_ready` errors. It does
  not download model files.

Connect with a WebSocket library that supports the named subprotocol, for
example `ws://127.0.0.1:1129/v1/tts`, subprotocol `sura.tts.v1`.

## Server events

Immediately after a successful WebSocket upgrade, the server sends one text
event:

```json
{"type":"ready","protocol_version":1,"sample_rate":24000,"channels":1,"encoding":"s16le"}
```

If the model or configured WAV could not be loaded, it instead sends:

```json
{"type":"not_ready","code":"model_unavailable","message":"configured model or reference audio is unavailable or invalid","protocol_version":1}
```

For example, the seeded start below receives
`{"type":"turn_accepted","turn_id":"turn-1","delivery_mode":"dialogue","seed":41}`.
Normal
completion receives `turn_complete`; a successfully fenced cancellation
receives `cancelled`. Errors have `type`, stable `code`, and `message`, plus
`turn_id` when the request names one. The supported current codes are
`not_ready`, `invalid_message`, `invalid`, `duplicate_turn`, `busy`,
`unknown_turn`, `turn_closed`, `limit_exceeded`, `input_backpressure`,
`unknown_persona`, `unknown_profile`, `unknown_type`, `output_backpressure`,
`inference_failed`, `internal_state`, and `cancel_failed`.

## Client controls

```json
{"type":"start","turn_id":"turn-1","persona_id":"default","emotion_id":"neutral","seed":41}
{"type":"text","turn_id":"turn-1","text":"Hello there."}
{"type":"profile","turn_id":"turn-1","persona_id":"sura","emotion_id":"excited"}
{"type":"silence","turn_id":"turn-1","duration_ms":1000}
{"type":"end","turn_id":"turn-1"}
{"type":"cancel","turn_id":"turn-1"}
```

- Omit `start.seed` to inherit `turn_options.default_seed` from `GET /v1/info`.
  Supply a JSON integer from `0` through `9223372036854775807` to restart
  sampling with that seed for every segment of this turn, even after a
  profile change. JavaScript clients using `Number` should stay at or below
  `9007199254740991` for exact representation. Use `-1` for fresh randomness
  per segment. In that case `turn_accepted.seed` reports `-1`. Strings,
  null, booleans, floating-point values and out-of-range integers return
  `invalid_message` before admission.
- `start.delivery_mode` is optional and accepts `dialogue` or `realtime`;
  omission selects `dialogue`. The successful `turn_accepted` response reports
  the effective mode. `realtime` sends audio frames as native inference
  produces them. `dialogue` holds each successfully synthesized text segment
  until synthesis of that segment finishes, then sends its frames in sequence.
  A segment larger than the fixed 1 MiB dialogue-segment buffer fails with
  `output_backpressure`; partial failed/cancelled segment audio is not sent.
- Before a dialogue segment's audio frames, the server sends `segment_ready`
  with `segment_index`, `first_audio_sequence`, and `next_audio_sequence`
  (exclusive), the effective `persona_id` and `emotion_id`, and `text` holding
  the exact flushed text used to synthesize that segment. The segment is
  already fully generated when this event is sent; it is placed before the
  corresponding audio frames so clients can display the text as a subtitle or
  caption when playback begins. The event marks segment readiness, not turn
  completion.
  Silence retains the ordered `silence_inserted` event and is sent as its own
  buffered audio interval. The serialized `segment_ready` control message is
  bounded by the server's control-output limit; an oversized text payload
  fails with `output_backpressure`. Realtime mode does not emit
  `segment_ready`.

Example dialogue readiness event:

```json
{"type":"segment_ready","turn_id":"turn-1","segment_index":0,"first_audio_sequence":0,"next_audio_sequence":18,"persona_id":"default","emotion_id":"neutral","text":"Hello there."}
```
- `start` requires a nonempty `turn_id`. `persona_id` may be omitted to use the
  configured default. A supplied persona must be present in the discovered
  catalog. `emotion_id` selects a profile WAV by basename. Each segment uses
  its selected profile's speaker/code conditioning and reference transcript.
  If the known persona has no matching profile, the default persona's
  `neutral.wav` is used, so that fallback does not satisfy a request for the
  missing emotion. An unknown persona is an `unknown_persona` error.
- A turn ID may be accepted only once per connection. At most 1,024 accepted
  IDs are retained per connection; later starts are rejected to keep ID
  history bounded.
- Only one inference turn can run across all connections for the loaded model.
  A competing valid `start` receives `busy`; its ID is not consumed.
- `text` must contain a nonempty string, at most 16 KiB per message. A turn is
  limited to 1 MiB cumulative text and 64 KiB of not-yet-consumed input. An
  input over the pending bound receives `input_backpressure` and is not added.
- `profile` requires an active `turn_id` and explicit `persona_id` and
  `emotion_id`. The pair must exist in the loaded catalog; unknown IDs return
  `unknown_persona` or `unknown_profile`. Explicit profile changes never use
  the start-time neutral fallback. Profile controls are ordered with text and
  bounded to 64 KiB of queued control data per turn; exceeding this bound
  returns `input_backpressure`.
- A profile control flushes buffered preceding text using the current profile.
  If a native segment is already running, it finishes under the profile it
  started with. The change then takes effect for later text and the server
  sends `profile_changed` with the effective IDs and `next_audio_sequence`.
  Audio frames retain the same turn ID and increasing sequence. The event is
  ordered after old-profile audio and before any new-profile audio. A profile
  change does not complete the turn.
- `silence` requires an integer `duration_ms` from 1 through the advertised
  `max_silence_duration_ms` (currently 60,000). It is ordered with text and
  profile controls. On reaching it, the server synthesizes preceding buffered
  text with the current profile, then appends zero-valued mono PCM16 audio at
  24 kHz for that duration. Silence uses ordinary binary audio frames, the
  same turn ID, and continuous sequence numbers. `silence_inserted` follows
  all frames for the pause and reports `duration_ms`,
  `first_audio_sequence`, and `next_audio_sequence`; following text continues
  in the same turn. Silence does not end the turn. Ordered controls share a
  64 KiB pending-input limit, and the normal audio queue/backpressure rules
  apply.
- `end` closes text input. The service synthesizes complete paragraphs when it
  sees a blank line (`\n\n`); any remaining text is synthesized at `end`.
  Without paragraph boundaries, synthesis begins after `end`.
- `cancel` discards queued input and requests cooperative native cancellation.
  It receives `cancelled` only after inference has returned and queued/in-flight
  audio for that turn has been fenced. Native CPU work may continue until the
  current engine operation returns. After `cancelled`, no audio for that turn
  is sent.
- Unknown turn IDs and invalid state transitions return errors. Extra JSON
  object fields are currently ignored.

## Focused dialogue-mode verification

The local executable compiled successfully after adding per-turn
`delivery_mode`, bounded dialogue-segment buffering, and text-bearing
`segment_ready`:

```sh
cmake --build build --target sura-server --parallel 4
```

The following model-backed checks used the local Base Q4_K_M model pair,
default neutral persona, CPU backend, 3 talker and 3 codec threads, and stream
width 4:

```sh
python3 tools/websocket-profile-switch-test.py --host 127.0.0.1 --port 1130 \
  --backend cpu --delivery-mode dialogue \
  --voice-segment 'default/neutral=Caption arrives before its segment audio.' \
  --output-dir /tmp/sura-dialogue-subtitle-check

python3 tools/websocket-profile-switch-test.py --host 127.0.0.1 --port 1129 \
  --backend cpu --delivery-mode dialogue \
  --voice-segment 'default/neutral=Verify the completed dialogue segment.' \
  --output-dir /tmp/sura-dialogue-acceptance-verified

python3 tools/websocket-profile-switch-test.py --host 127.0.0.1 --port 1129 \
  --backend cpu --delivery-mode realtime \
  --voice-segment 'default/neutral=Verify explicit realtime chunk streaming.' \
  --output-dir /tmp/sura-realtime-acceptance
```

The current text/subtitle check returned `segment_ready` with the exact text,
`default/neutral`, and sequence range `[0,10)` before the first binary audio
frame; it then returned contiguous PCM16 and `turn_complete`. Earlier dialogue
and realtime checks also returned valid contiguous PCM16 sequences and
`turn_complete`; dialogue emitted `segment_ready`, while realtime did not. The existing
`tools/websocket-acceptance.py --host 127.0.0.1 --port 1129` suite passed
audio framing, input backpressure, cancellation fencing, cancel-after-audio,
single-inference busy admission, disconnect recovery, and a subsequent
connection. Its short synthesis log reported 4.00 seconds of audio in 5.17
seconds (RTF 1.293, wall time divided by audio duration).

These are protocol/runtime checks. Playback continuity on a physical audio
device, dialogue between successive text/profile segments, segments reaching
the 1 MiB cap, and slow-client behavior with large dialogue segments still
need model-backed verification. The local sample had output under the bound.

## Binary audio frames

Each audio chunk is one WebSocket binary message. All multi-byte header fields
are unsigned big-endian integers; PCM samples are signed 16-bit little-endian.

| Offset | Size | Meaning |
| ---: | ---: | --- |
| 0 | 4 bytes | ASCII magic `SURA` |
| 4 | 1 byte | Binary framing version, `1` |
| 5 | 2 bytes | Turn ID byte length |
| 7 | 4 bytes | Per-turn audio chunk sequence number, starting at zero |
| 11 | variable | UTF-8 turn ID bytes |
| following | variable | Mono 24 kHz signed PCM16 little-endian audio samples |

The ready event supplies the constant sample rate, channel count, and encoding.
Every chunk carries its turn ID and sequence number. Chunks are sent in
sequence order, and `turn_complete` follows the last queued chunk. The server
converts native float PCM to PCM16 with clipping. The client should discard
buffered chunks when it cancels a turn.

## Focused silence-control verification

Built the Release CPU server and ran the configurable client with Sura's
`cheerful` and `sadness` profiles, a 1,000 ms silence after each segment, and
the required local reference transcripts. The client verified both silence
payloads contained exactly 48,000 zero bytes, the reported sequence ranges
were present, the full turn sequence was contiguous, and `turn_complete` was
received. It produced `combined.wav`, per-profile WAVs, separate silence WAVs,
and `result.json` under
`outputs/silence-test-2026-12-18-final/` (local generated output, not source).

Reproduce from the project directory with:

```sh
python3 tools/websocket-profile-switch-test.py \
  --start-server --server-binary /tmp/sura-server-output-release/sura-server \
  --models-dir ../models --personas-dir personas --cache-dir cache/conditioning \
  --backend cpu --threads 3 --codec-threads 3 --stream-frames 4 \
  --persona sura --require-reference-texts \
  --segment 'cheerful=This is a short test before a pause.' \
  --segment 'sadness=This is the next line after silence.' \
  --silence-after-ms 1000 \
  --output-dir outputs/silence-test-2026-12-18-final
```

## Current asset and readiness limits

The WAV reader accepts only RIFF PCM16, mono, 24 kHz files up to 20 MiB. It does
not downmix or resample. Persona profiles live at
`<personas-dir>/<persona-id>/<profile-id>.wav`; root `catalog.json` defines
valid profile/emotion IDs. Each persona may include `reference_texts.json`, an
object mapping WAV stems to transcript strings. A matching `.txt` file is also
accepted when the manifest has no entry for that WAV. Transcript text is passed
as private Base-model reference text. Each discovered persona must include `neutral.wav`. Extracted speaker and
codec conditioning is cached under `--cache-dir`; entries are keyed by decoded
reference audio, model file signatures, engine revision, and cache format.
Invalid entries are regenerated. Cache write failure does not fail synthesis.
Transcript contents and conditioning data are not logged.
When a transcript is present, synthesis passes the profile's speaker embedding,
cached reference codes, and transcript to the native ICL path. Without a
transcript, the adapter uses speaker-only cloning because the native API
requires a transcript whenever RVQ reference codes are supplied.

## Focused smoke check

With a running service, verify the handshake and readiness/control validation:

```sh
python3 tools/websocket-smoke.py --host 127.0.0.1 --port 1129
```

The smoke client uses only Python's standard library. With valid assets it
checks the `ready` event and invalid-turn response. With missing/invalid assets
it checks that the listener upgrades the WebSocket and reports `not_ready`.

For a ready service with valid model and persona files, run the focused native
acceptance client:

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129
```

To run only the cancellation check that waits for the first audio frame before
cancelling, add `--only-cancel-after-audio`.

It generates one short turn and validates audio frame headers, turn IDs,
sequence numbers, PCM16 payload lengths, and completion. It then queues text
while inference is occupied to exercise input backpressure, requests
cancellation and checks that no audio arrives after its acknowledgement, and
disconnects a client before checking that a later connection can start a turn.
The full acceptance client also has `--only-output-backpressure`. Start the
server with a small queue limit (for example
`--max-audio-queue-bytes 65536`), then run the client with its server PID:

```sh
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-output-backpressure --pid "$SERVER_PID" \
  --audio-queue-bytes 65536 --stall-seconds 45
```

The client sets a small TCP receive window before connecting and stops reading
audio during synthesis. It checks for `output_backpressure`, verifies no more
audio arrives for the failed turn, samples server RSS, then starts and cancels
a later turn on the same connection. RSS sampling uses Linux `/proc`.

To check the normal 1 MiB default, start the server without
`--max-audio-queue-bytes`. Increase the WebSocket idle timeout for the long
stalled-reader check and redirect stderr so the client can detect the server's
queue-overflow log immediately:

```sh
# Terminal 1: the server uses its normal 1 MiB queue default.
./build/sura-server --talker "$TALKER" --codec "$CODEC" \
  --persona-wav "$PERSONA_WAV" --host 127.0.0.1 --port 1129 \
  --websocket-idle-timeout-seconds 900 \
  2>/tmp/sura-server-output-pressure.log
```

```sh
# Terminal 2:
python3 tools/websocket-acceptance.py --host 127.0.0.1 --port 1129 \
  --only-output-backpressure --pid "$SERVER_PID" \
  --audio-queue-bytes 1048576 --stall-seconds 600 \
  --log-file /tmp/sura-server-output-pressure.log
```

The acceptance client repeats the spoken stimulus for the default-size run so
the stalled connection can accumulate over 1 MiB of queued output. On this
CPU-only host, allow several minutes for inference.
This client uses a long prompt to keep inference occupied; cancellation may
wait for native prompt prefill to finish and can take over a minute on a CPU.
Run the focused two-client and active-disconnect checks separately with
`--only-concurrency` and `--only-disconnect-during-inference`. Both wait for
the first audio frame before testing admission or disconnect behavior.

Verified on 2026-12-18 against a CPU-only Debug build with the 0.6B Q4_K_M
talker/codec pair, the licensed default neutral persona, and two talker plus
two codec threads on an Intel Core i5-10500T:

- The valid-asset WebSocket became `ready`. One short turn completed with 11
  correctly ordered audio messages containing 136,320 mono PCM samples
  (5.68 seconds); first audio arrived 6.11 seconds after the request began.
  The native log recorded 60.53 seconds total and RTF 10.66 for that turn.
- Input queue backpressure was reproduced. Cancellation was acknowledged after
  the native call returned, and no audio was observed after the acknowledgement.
  For the long stress prompt, native prefill took about 69.97 seconds before
  the engine reached its first cancellable decode step. Cancellation is
  cooperative and can therefore be slow during prefill.
- A separate run cancelled immediately after receiving the first audio frame.
  The service acknowledged cancellation and the client observed no later audio
  for that turn.
- A client disconnected during an open turn; a later connection started and
  cancelled a turn successfully.
- With one turn actively producing audio, a second connection received
  `busy`. After the first turn was cancelled and its output fenced, the second
  connection successfully retried the same turn ID and was admitted.
- A client disconnected after receiving audio during active inference. A new
  connection initially waited for admission, then started and cancelled a turn
  after the disconnected inference released its slot.
- The server was stopped with SIGINT, launched again with the same model and
  persona assets, and passed the ready WebSocket handshake and validation
  smoke check after restart.
- With the application audio queue set to 65,536 bytes and the client not
  reading, the service returned `output_backpressure` after four audio frames.
  The client observed no later audio for that failed turn; a subsequent turn
  on the same connection was accepted and cancelled. During the 45-second
  stalled-reader interval on the warmed server, RSS rose from 2,747 MiB to a
  2,752 MiB peak (5.1 MiB delta) and stayed at that peak afterward. A cold
  first inference raised RSS by 243 MiB as native inference buffers were
  allocated; subsequent pressure did not cause continued growth. The client
  receive buffer was 2,304 bytes as reported by Linux after setting its
  minimum. The process remained alive and passed the ready smoke check after
  the pressure scenario. This exercised the same queue code with a 64 KiB
  configured cap.
- The normal 1 MiB default was checked separately using a Release CPU build,
  three talker and three codec workers, and a 900-second WebSocket idle timeout.
  With the client stalled, the server logged `output_backpressure`; the client
  observed the error, received no later audio for the failed turn, and admitted
  a recovery turn. Three audio messages were already in the TCP/WebSocket path
  when the application queue reached its limit. RSS rose from 2,502 MiB to a
  2,751 MiB peak (249 MiB delta) during cold inference initialization. The
  acceptance command completed in about 35 seconds on the Intel Core
  i5-10500T. This resolves the prior default-size check that had ended in a
  connection reset when the server retained its shorter idle timeout.

This focused check did not stress more than two clients or verify audio
playback quality. The restart check confirms startup readiness only; it does
not cover persistent asset state or Docker restarts.
The earlier missing-assets check also passed: the protocol upgrade succeeded, the service reported
`not_ready/model_unavailable`, malformed JSON returned `invalid_message`, and
`start` returned `not_ready`. These are local acceptance observations, not a
performance benchmark or production acceptance result.

## Seed verification

`ctest --preset release` passed all six checks, including invalid
`SURA_SEED` startup values and discovery of the configured default.
With `SURA_SEED=41` in `.env`, the release CPU build in overlap mode
passed `python3 tools/websocket-acceptance.py --port PORT --only-seed`
using the bundled neutral voice. Replace `PORT` with the listening port.
The three seed-41 turns produced identical PCM for “Hello there.” and
seed 42 produced different PCM. This result applies to that build and host.

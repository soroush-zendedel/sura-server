# WebSocket protocol v1

This document records the implemented local service protocol. Product scope
and release acceptance remain authoritative in the [main README](../README.md).
The service is an early integration: model selection/download, persona catalog,
audio resampling/downmixing, Docker, and Sura-client integration are separate
remaining phases.

## Connection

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

Accepted turns receive `{"type":"turn_accepted","turn_id":"…"}`. Normal
completion receives `turn_complete`; a successfully fenced cancellation
receives `cancelled`. Errors have `type`, stable `code`, and `message`, plus
`turn_id` when the request names one. The supported current codes are
`not_ready`, `invalid_message`, `invalid`, `duplicate_turn`, `busy`,
`unknown_turn`, `turn_closed`, `limit_exceeded`, `input_backpressure`,
`unknown_persona`, `unknown_profile`, `unknown_type`, `output_backpressure`,
`inference_failed`, `internal_state`, and `cancel_failed`.

## Client controls

```json
{"type":"start","turn_id":"turn-1","persona_id":"default","emotion_id":"neutral"}
{"type":"text","turn_id":"turn-1","text":"Hello there."}
{"type":"end","turn_id":"turn-1"}
{"type":"cancel","turn_id":"turn-1"}
```

- `start` requires a nonempty `turn_id`. `persona_id` may be omitted; if
  provided, it must equal the one configured with `--persona-id`. The only
  supported `emotion_id` value is `neutral`.
- A turn ID may be accepted only once per connection. At most 1,024 accepted
  IDs are retained per connection; later starts are rejected to keep ID
  history bounded.
- Only one inference turn can run across all connections for the loaded model.
  A competing valid `start` receives `busy`; its ID is not consumed.
- `text` must contain a nonempty string, at most 16 KiB per message. A turn is
  limited to 1 MiB cumulative text and 64 KiB of not-yet-consumed input. An
  input over the pending bound receives `input_backpressure` and is not added.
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

## Current asset and readiness limits

The current CLI requires explicit talker, codec, and reference WAV paths. The
WAV reader accepts only RIFF PCM16, mono, 24 kHz files up to 20 MiB. It does not
downmix or resample. Only one configured persona ID and the neutral profile
are available. These are implementation limits for this phase; the product
requirements for persona catalogs and audio normalization remain open for the
asset-operations phase.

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

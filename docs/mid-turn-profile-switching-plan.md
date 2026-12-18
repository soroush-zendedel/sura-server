# Mid-turn persona and emotion profile switching

## Status and authority

The ordered `profile` control, strict profile validation, worker boundary
flush, `profile_changed` event, bounded queued-control accounting, and `/v1/info`
discovery are implemented. Product requirements and acceptance criteria remain
authoritative in the [main README](../README.md). Wire details are documented
in [`websocket-protocol.md`](websocket-protocol.md). Focused WebSocket ordering
acceptance has passed; edge-case checks and listening-based emotion assessment
remain pending.

## Goal

Let a client change the persona/emotion reference while streaming text into one
logical synthesis turn. The change must affect text submitted after the change
and must not end the turn. All generated audio remains part of the same turn
and one ordered audio stream.

The selected profile is a reference WAV, its extracted speaker/codec
conditioning, and its matching transcript. An emotion ID is not a native Qwen
instruction. Audible emotional fidelity must be verified through
model-backed listening checks; the protocol can guarantee which reference
profile is used, not that every output perfectly matches its label.

## Proposed control message

Add an ordered `profile` control to the existing WebSocket connection:

```json
{"type":"profile","turn_id":"turn-1","persona_id":"sura","emotion_id":"excited"}
```

Both IDs are required on this message. The server validates the pair against
the loaded persona catalog and profile list. `start` continues to select the
initial profile for the turn; later `profile` messages replace it for
subsequent text. An omitted `emotion_id` on `start` retains the configured
neutral default.

## Ordering and synthesis behavior

1. WebSocket controls are processed in arrival order for the active turn.
2. Text accepted before a `profile` message belongs to the old profile. The
   profile message flushes any buffered text as a segment under that profile.
3. If native synthesis is already processing a segment, it finishes with the
   profile it started with. The profile change is applied only after that
   native operation returns; native work is not interrupted or mutated.
4. After the old segment and its audio have been queued, the server applies the
   new profile and emits `profile_changed` with the effective IDs and the next
   audio sequence number. No audio from the new profile may precede this event.
5. Text received after the profile message is synthesized with the new
   profile. A later profile message repeats the same boundary behavior.
6. `profile` never emits `turn_complete`. Only `end` closes text input and
   completes the turn; `cancel` keeps its existing cancellation and output
   fencing behavior.

The response event is:

```json
{"type":"profile_changed","turn_id":"turn-1","persona_id":"sura","emotion_id":"excited","next_audio_sequence":8}
```

`profile_changed` is sent only once the selection has taken effect. Clients
can use `next_audio_sequence` to associate subsequent binary frames with the
new profile. The audio frame format and turn ID do not change.

## Errors and bounds

- An unknown persona or an emotion absent from the catalog/profile pair returns
  `unknown_persona` or `unknown_profile`; the current profile remains active.
- Do not silently substitute the default neutral profile for an explicit
  profile change. An accepted change must resolve to the requested pair.
- Reject profile changes before `start`, after `end`, or after cancellation
  using the existing invalid-state/error behavior.
- Bound queued text and profile controls. Profile changes must not create an
  unbounded queue while native inference is finishing the current segment.
- A failed flush or synthesis follows the existing turn failure behavior and
  must not emit `profile_changed` for a profile that was never applied.

## Runtime and state design

- Reuse the conditioning already loaded for each persona/profile. A profile
  change must not reload the model, reread the WAV, or re-extract `.spk`/`.rvq`
  during a turn.
- Represent queued inputs as ordered events (text, profile change, end, and
  cancellation) so the worker observes exactly the order received by the
  WebSocket session.
- Keep one turn ID and monotonically increasing audio sequence across all
  profile segments. Do not let another connection interleave inference; retain
  the current single-active-inference admission policy.
- Keep debug diagnostics aligned with the active/effective profile and report
  profile transitions only while a debug observer is connected.

## Focused acceptance criteria

- A turn starts with the requested initial persona/emotion and all initial
  segments use that profile's conditioning and transcript.
- Switching profiles flushes prior buffered text with the old profile, waits
  for an in-flight native segment to return, and applies the new profile only
  afterward.
- `profile_changed` precedes every audio frame generated with the new profile;
  sequence numbers remain increasing and every frame keeps the original turn
  ID.
- Multiple profile changes, a change with no preceding buffered text, and a
  change while waiting for more LLM text all follow the same ordering rules.
- Missing/unknown profile changes fail without changing the active profile or
  causing a neutral fallback.
- `end`, `cancel`, backpressure, disconnect, output fencing, and turn-ID reuse
  retain their documented behavior across profile changes.
- Compare output for representative emotional references with listening tests.
  Record model/runtime version, profiles, transcripts, and observations; do not
  claim categorical emotion accuracy from protocol selection alone.

## Implementation status

- Implemented ordered typed text/profile inputs and profile-boundary flushing.
- Implemented explicit catalog pair validation. Invalid switches are rejected
  without applying the start-time neutral fallback.
- Implemented the `profile_changed` acknowledgment with the next audio sequence
  and advertises the control, fields, response event, and control bound through
  `/v1/info`.
- Implemented a 64 KiB bound for queued profile-control data per turn.
- Updated the main README, interface reference, and WebSocket protocol.
- Fixed the native adapter to omit RVQ codes when no profile transcript is
  available; the pinned API requires `ref_spk_emb` and `ref_text` whenever
  `ref_codes` are supplied.
- Build verification: `cmake --build /tmp/sura-server-output-release --target
  sura-server --parallel 4` completed successfully.
- Live WebSocket check on 2026-12-18 used Qwen3-TTS-0.6B Base Q4_K_M,
  CPU Release, 3 talker and 3 codec workers, and stream width 4. One `sura`
  turn started with `cheerful`, switched to `sadness` and `excited`, and ended
  normally. `profile_changed` boundaries were sequence 11 and 22; audio
  sequences 0–32 were contiguous, audio followed both switches, and every
  frame retained the turn ID. The server used a temporary persona root with
  mono 24 kHz PCM16 Sura profile WAVs. No reference transcripts were supplied,
  so this run exercised speaker-only conditioning, not transcript-conditioned
  ICL.
- Generated WAVs and event/sequence metadata are in
  [`outputs/profile-switching/sura-2026-12-18/release-cpu-3x3/`](../outputs/profile-switching/sura-2026-12-18/release-cpu-3x3/).

After correcting the transcript path, another live check used the actual Sura
`reference_texts.json`, the full persona catalog, and the reusable client
[`tools/websocket-profile-switch-test.py`](../tools/websocket-profile-switch-test.py):

```sh
python3 tools/websocket-profile-switch-test.py \
  --start-server --server-binary "$SERVER_BINARY" --backend cpu \
  --threads 3 --codec-threads 3 --stream-frames 4 \
  --persona sura --require-reference-texts \
  --cache-dir cache/conditioning --personas-dir personas --models-dir models \
  --segment 'cheerful=This test begins with the cheerful Sura profile and its matching reference transcript.' \
  --segment 'sadness=The same turn now switches to the sad Sura profile with its matching transcript.' \
  --segment 'excited=The last section uses the excited Sura profile and its matching reference transcript.'
```

The Release CPU run completed with 107 contiguous audio frames and
`profile_changed` sequence boundaries 32 and 67. The server log confirmed
`Latent ICL ref_codes` for all three selected emotions, and the client confirmed
that each selected profile has a transcript in the local manifest. Startup
created 26 fresh `.spk`/`.rvq` cache pairs (25 Sura profiles and default
neutral); the rerun reused all 26 entries. Output WAVs, `metadata.json`, and
`server.log` are under
[`outputs/profile-switching/sura-2026-12-18/transcript-icl-cpu/`](../outputs/profile-switching/sura-2026-12-18/transcript-icl-cpu/).

Twenty-one unsupported original Sura WAVs were moved to the local quarantine
`personas-unsupported/sura/2026-12-18/`, outside the persona catalog root;
each active replacement now uses mono 24 kHz PCM16. The quarantine includes
original SHA-256 hashes and input
formats. The manifest contains no transcript for `anxious`, so that profile
continues to use speaker-only conditioning unless a transcript is supplied.
The four profiles that had already been converted before quarantine remain in
the active persona directory; their prior source files were unavailable to
preserve in the quarantine.

Remaining acceptance work is to test unavailable profile rejection, end/cancel
races, and backpressure, then listen to representative outputs to assess their
audible emotion. The WAV reader still requires mono 24 kHz PCM16 input.

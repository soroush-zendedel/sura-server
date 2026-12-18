# Real-time playback development plan

## Status and authority

Planning only. The server currently streams turn-associated mono 24 kHz
signed 16-bit PCM over WebSocket `/v1/tts`. Existing conversation clients
consume the frames and write WAV files; they do not play audio during
generation. This document proposes two independent playback tracks. Product
requirements and acceptance criteria remain authoritative in the
[main README](../README.md), and the current wire contract is in the
[WebSocket protocol guide](websocket-protocol.md).

## Goal

Let a user hear generated speech while `sura-server` is producing it, and
provide a repeatable way to assess first-audio delay, continuity, pauses,
profile changes, and recovery. Keep the existing WebSocket protocol as the
source of turn controls and audio until a separate transport is designed and
accepted.

The two tracks below are to be developed and accepted separately. The
WebSocket playback client is the direct test of the current endpoint. The
WebRTC track is a possible additional server transport for interoperable,
low-latency media playback; it does not replace or silently change WebSocket
behavior.

## Track A: playback client for existing WebSocket API

### Scope

Extend the local conversation/test client so it can play each PCM frame as it
arrives from `/v1/tts`, while retaining the existing WAV and metadata outputs.
It should work with a running server or the existing option to launch a local
server. It must use the documented WebSocket handshake, turn IDs, frame
metadata, and sequencing rather than a private shortcut into `qwentts.cpp`.

Keep the playback sink replaceable. Select a maintained cross-platform audio
output library or an explicitly configured local audio command only after
checking availability, licensing, buffering behavior, and support on the
project's target development platforms. Do not make VLC a requirement or
make an external player process the only supported output path.

### Playback behavior

- Start playback on the first valid audio frame; do not wait for turn end or
  for the combined WAV to be finalized.
- Feed frames in sequence order and preserve the 24 kHz mono PCM format.
- Use a bounded playback buffer. Define underflow behavior and report
  overflow/device errors clearly without blocking WebSocket receive handling.
- Preserve profile changes and inserted silence exactly as delivered by the
  server.
- Continue writing the combined/per-segment WAVs and metadata when playback
  is enabled.
- Provide a no-play mode for headless/reproducible checks and a clear device
  selection/error message where the chosen backend supports device selection.
- Do not log or persist audio beyond the existing test output behavior.

### Implementation sequence

1. Inspect the current client receive loop and choose a playback backend with
   the portability and maintenance constraints above.
2. Introduce a small audio-sink boundary so protocol reception, WAV writing,
   and playback have clear ownership and bounded handoff.
3. Add opt-in playback to the configurable WebSocket test client, then expose
   it through `default-sura-conversation.py` and the Sura story script.
4. Document setup, supported platforms/devices, buffering controls, and
   troubleshooting in `tools/README.md`; update the main README and interface
   reference if this adds supported user-facing configuration.

### Acceptance

- A user can run the default/Sura conversation and hear speech before the
  conversation turn completes, while the same run produces valid WAVs.
- Received and played frame counts, sequence order, sample format, and final
  WAV duration agree; profile transitions and intentional silence are audible.
- Playback starts without unbounded prebuffering and remains responsive while
  the server generates audio.
- A missing/failed audio device produces an actionable error; headless mode
  still works.
- Measure and record request-to-first-audio and first-frame-to-audible delay,
  playback buffer size, and any underruns on identified hardware. Separate
  server generation delay from client/device buffering where observable.

## Track B: WebRTC media transport

### Scope

Design and implement WebRTC as a separate real-time media transport only after
Track A provides a listening baseline. WebRTC would carry generated audio to
standard WebRTC clients, with the server or a companion gateway adapting the
existing PCM frames into timed media. Preserve WebSocket for turn control and
existing clients unless a later protocol decision explicitly changes that
contract.

The implementation placement is open: native WebRTC inside `sura-server`, a
companion gateway consuming its WebSocket API, or another architecture must
be evaluated against packaging complexity, latency, resource use, and
operational boundaries. Do not choose an SDK, signaling protocol, codec, or
gateway until a design review records current platform support, license,
maintenance, and interoperability evidence.

### Design decisions before implementation

- Define signaling and session lifecycle, including how a client associates
  a WebRTC session with a WebSocket turn and persona/profile controls.
- Define whether WebSocket carries control only or remains the complete
  fallback transport, and how disconnect/cancel propagates across transports.
- Select codec and packetization based on target-client support and measured
  latency/quality. Document sample-rate conversion, if any, and its cost.
- Define jitter buffering, packet loss behavior, timestamps, end-of-turn,
  silence, and profile-boundary behavior.
- Define ICE configuration and the deployment network requirements. Keep
  endpoints private by default; specify authentication, authorization, TLS,
  origin policy, and public-network exposure before enabling it beyond a
  trusted private network.
- Bound per-session media queues and define slow-client behavior without
  blocking native inference or WebSocket control handling.
- Decide whether media sessions share the existing single-inference
  admission policy; expose busy/error behavior consistently.

### Implementation sequence

1. Prototype the selected WebRTC library/gateway with prerecorded PCM to
   validate target-client interoperability and deployment requirements.
2. Connect a live WebSocket turn to the media sender with bounded queues and
   explicit timestamps; maintain cancellation fences and frame ordering.
3. Add signaling/session API and document configuration in the main README
   and `docs/interface-reference.md` in the same change.
4. Add focused tests for media lifecycle, slow receivers, cancellation,
   disconnect recovery, and resource bounds; then run model-backed listening
   and latency checks.

### Acceptance

- At least one documented target client can play generated speech while the
  turn is still being synthesized.
- Audio timing and continuity are acceptable under the documented network
  conditions; first audible audio and end-to-end delay are measured.
- Persona/profile changes, explicit silence, turn completion, cancellation,
  busy admission, and disconnects retain defined behavior across transports.
- A slow or disconnected receiver cannot create unbounded memory growth,
  block inference, or cause post-cancel audio to be heard.
- Private-network defaults, signaling exposure, authentication/TLS boundary,
  supported platforms, runtime dependencies, and resource costs are
  documented and verified.

## Relationship to deployment and product decisions

Track A can be developed and exercised against the current local service
before Docker packaging. Track B adds transport and network requirements that
must be considered during Docker design, but its design and prototype can be
reviewed independently. Neither track claims that the current service has a
browser-playable media URL. Current support remains the WebSocket PCM API;
playback client and WebRTC support become implemented features only after
their respective acceptance criteria pass.

# Real-time playback development plan

## Status and authority

Track A is implemented locally: `tools/realtime-playback.py` plays incoming
PCM from `/v1/tts` and supports ordered multi-profile dialogue lines with
inserted silence. Track B has a local development prototype:
`tools/webrtc-gateway.py` bridges a browser WebRTC peer to the existing
WebSocket API and `tools/webrtc-player.html` loads server profiles and plays
multi-speaker conversations with captions. A peer can play sequential
conversations over its persistent media track. This does not add WebRTC to the
C++ service. Browser/network acceptance remains open. The server currently
sends turn-associated mono 24 kHz signed 16-bit PCM
over WebSocket `/v1/tts`. Product requirements and acceptance criteria remain authoritative in the
[main README](../README.md), and the current wire contract is in the
[WebSocket protocol guide](websocket-protocol.md).

## Goal

Let a user hear generated speech while `sura-server` is producing it, and
provide a repeatable way to assess first-audio delay, continuity, pauses,
profile changes, and recovery. Keep the existing WebSocket protocol as the
source of turn controls and audio until a separate transport is designed and
accepted.

The two tracks are separate. The WebSocket client exercises the current
endpoint directly. The WebRTC gateway is an adapter and does not replace or
silently change WebSocket behavior. See the [gateway guide](webrtc-gateway.md)
for the path between the browser, gateway, and server.

## Track A: playback client for existing WebSocket API

### Scope

The implemented `realtime-playback.py` connects to a running server, submits
one text turn or multiple ordered `PERSONA/EMOTION=TEXT` lines, and plays PCM
frames through the local audio device. It uses the documented WebSocket
handshake, turn IDs, frame metadata, and sequence behavior. In dialogue mode
it inserts a configurable silence interval between supplied lines. It does
not launch the server or write WAV files.

The current playback sink uses optional `sounddevice`/PortAudio. It does not
depend on VLC. A different sink can be evaluated if target-platform support
requires it.

### Playback behavior

- Start playback on the first valid audio frame; do not wait for turn end or
  for the combined WAV to be finalized.
- Feed frames in sequence order and preserve the 24 kHz mono PCM format.
- Use a bounded playback buffer. Define underflow behavior and report
  overflow/device errors clearly without blocking WebSocket receive handling.
- Preserve profile changes and inserted silence exactly as delivered by the
  server.
- The helper conversation client continues to save WAVs; the playback tool is
  intended for live listening and currently does not save them.
- A no-play mode and device selection remain open improvements.
- Do not log or persist audio beyond the existing test output behavior.

### Implementation sequence

1. Inspect the current client receive loop and choose a playback backend with
   the portability and maintenance constraints above.
2. Introduce a small audio-sink boundary so protocol reception, WAV writing,
   and playback have clear ownership and bounded handoff.
3. Add opt-in playback to the configurable WebSocket test client, then expose
   it through `default-sura-conversation.py` and the Sura story script.
4. Documented setup, delivery mode, startup buffering, dialogue lines, and
   troubleshooting in `tools/README.md` and the main README.

### Acceptance

- A user can run the playback client and hear speech before the turn completes.
- Multiple profile lines play in order with the configured server-inserted
  silence between them.
- Received and played frame counts, sequence order, sample format, and final
  WAV duration agree; profile transitions and intentional silence are audible.
- Playback starts without unbounded prebuffering and remains responsive while
  the server generates audio.
- A missing/failed audio device produces an actionable error; headless mode
  still works.
- The user reported that the dialogue sample sounded as intended. A
  reproducible physical-device continuity measurement remains outstanding.

## Track B: WebRTC media transport

### Scope

The current prototype carries generated audio to a browser through a
companion gateway that adapts the existing PCM frames into timed media.
Preserve WebSocket for turn control and existing clients unless a later
protocol decision explicitly changes that contract. The prototype is for local
development and does not establish a production server transport.

The current implementation placement is a companion gateway consuming the
WebSocket API. Reconsider native WebRTC inside `sura-server` only if measured
deployment needs justify the additional coupling. The current prototype uses
aiortc, gateway-initiated offer/answer signaling through local HTTP, an ordered
data channel carrying PCM and sample-aligned cues, and
a data channel for commands/captions. Review supported platforms, maintenance,
and interoperability before treating those choices as production decisions.

The prototype forwards each WebSocket `segment_ready` event as caption JSON on
the data channel before forwarding that segment's PCM to the WebRTC track. The
caption includes text, persona/profile, and the sample offset in the upstream
24 kHz stream. Precise caption/audio synchronization across independently
delivered RTP and data-channel packets still needs measurement.

### Remaining design decisions

- Verify signaling and session lifecycle and how clients associate browser
  sessions with upstream WebSocket turn IDs.
- Decide whether the WebSocket bridge remains the fallback transport and
  measure disconnect/cancel propagation across both connections.
- Measure codec, packetization, and 24-to-48 kHz sample-rate conversion
  quality, latency, and cost on target clients.
- Verify jitter buffering, packet loss behavior, timestamps, end-of-turn,
  silence, and profile-boundary behavior.
- Define ICE configuration and the deployment network requirements. Keep
  endpoints private by default; specify authentication, authorization, TLS,
  origin policy, and public-network exposure before enabling it beyond a
  trusted private network.
- Bound per-session media queues and define slow-client behavior without
  blocking native inference or WebSocket control handling.
- Decide whether media sessions share the existing single-inference
  admission policy; expose busy/error behavior consistently.

### Implementation and follow-up sequence

1. Implemented prototype: local browser offer/answer signaling, a live WebSocket
   dialogue turn, bounded PCM FIFO, paced WebRTC audio, and text/profile
   captions on a data channel.
2. Verify browser interoperability, playback continuity, caption timing,
   cancellation, slow receiver behavior, disconnect cleanup, and resource
   bounds with valid model assets.
3. Decide whether this remains a companion gateway or whether deployment
   requirements justify a different placement. Define TLS, authentication,
   origin policy, ICE/TURN, and supported network boundaries before any
   non-local exposure.
4. Update server interface documentation only if a future decision adds
   WebRTC behavior to the C++ service itself.

### Acceptance

- The local browser prototype establishes a WebRTC session and can relay a
  live WebSocket dialogue turn. Blank-line-separated paragraphs allow earlier
  segments to play before the final paragraph finishes synthesis. A single
  paragraph is sent as one completed segment. Firefox 141 headless and an
  aiortc peer both established local sessions after the gateway became the
  offerer. Browser/model-backed audio verification remains outstanding.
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

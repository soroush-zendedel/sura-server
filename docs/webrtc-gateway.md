# Local WebRTC development gateway

## Status and authority

This is an optional development prototype in `tools/`; it is not part of the
`sura-server` runtime, Docker image, or supported production interface. The
[main README](../README.md) defines project requirements, and the
[WebSocket protocol guide](websocket-protocol.md) remains authoritative for
the server-facing protocol. The gateway consumes that existing API without
changing it.

## How the paths fit together

```text
Browser player
  ├─ HTTP offer/answer signaling ───────────────┐
  └─ WebRTC data channel: controls, captions, and PCM audio │
                                                  ▼
                                      tools/webrtc-gateway.py
                                                  │
                   existing WebSocket v1: start/text/end/cancel,
                   segment_ready text/profile, binary PCM16 audio
                                                  │
                                                  ▼
                                           sura-server
                                                  │
                                                  ▼
                                            qwentts.cpp
```

The browser requests a session over HTTP. The gateway creates the WebRTC offer
and data channel; the browser answers it and posts the answer back. The
gateway is the offerer because Firefox's non-trickle ICE flow can advertise
mDNS candidates before its responder is ready to answer lookups. Firefox's
responder becomes available after it receives the gateway's offer. This
avoids the failed negotiation seen when Firefox creates the offer.

The gateway is an adapter. It opens one existing `/v1/tts` connection for a
browser request, asks for `dialogue` delivery, and relays each
`segment_ready` caption and its following PCM frames. In dialogue mode the
server flushes complete paragraphs separated by a blank line as they arrive;
the last paragraph flushes when the turn ends. To hear early audio while a
multi-paragraph turn is still active, include blank lines between paragraphs.
A single paragraph is synthesized as one complete dialogue segment before
playback. Before sending text upstream, the gateway normalizes line endings and
collapses repeated blank-line separators to one `\n\n` boundary. This avoids
empty dialogue flushes while retaining each real paragraph boundary. The
browser receives captions and bounded 24 kHz mono PCM blocks on the same
ordered reliable data channel. An AudioWorklet renders the blocks and advances
message cues on that exact sample clock. The gateway waits for sample
acknowledgements and applies upstream backpressure when more than 500 ms of
audio is outstanding.
It does not connect to `qwentts.cpp` or add a new server-side WebRTC endpoint. WebSocket
remains the control, inference, and fallback transport; WebRTC is an optional
last-mile media transport.

## Run locally

Create an isolated Python environment and install the optional dependencies:

```sh
python3 -m venv /tmp/sura-webrtc-venv
/tmp/sura-webrtc-venv/bin/pip install -r tools/requirements-webrtc.txt
```

Start `sura-server` with model and persona assets as described by its README,
then run the gateway from the project directory:

```sh
/tmp/sura-webrtc-venv/bin/python tools/webrtc-gateway.py \
  --sura-url ws://127.0.0.1:1129/v1/tts
```

To preload a saved history, add `--conversation-file /path/to/chat.json`.
Conversations are stored in SQLite at
`~/.local/share/sura-server/webrtc-conversations.sqlite3` by default. Choose
another location with `--conversation-db /path/to/conversations.sqlite3`.
The gateway creates a uniquely named conversation automatically on first run
and restores the active one on later runs. A supplied `--conversation-file` is
imported only when the database has no saved conversations.

Open `http://127.0.0.1:1221/` for the browser page. `GET /api` on port 1221
returns a JSON API index listing the gateway's routes; `/api/info` and
`/api/catalog` proxy the configured server's corresponding information. This
keeps browser and other gateway clients on the gateway origin. The page loads the persona/profile catalog
through the gateway's local `/api/catalog` proxy and establishes WebRTC
automatically. Choose a saved conversation or create a new one. The page
autosaves message additions, conversation name, and default silence to SQLite;
its list also shows saved conversations for switching between histories. It
checks for messages added through the HTTP API every 10 seconds and displays
them in the open conversation. The player also checks `/api/server/revision`
every 30 seconds; that endpoint fingerprints proxied server info and catalog.
Settings provide a manual refresh of both. Segment captions are queued against
their audio sample offsets and highlighted when the browser media playhead
reaches those offsets; there is no separate
floating caption overlay. The compact top bar has clickable **Status** and
**Messages** buttons; the latter includes received captions. History, file
actions, and the conversation's **Default pause** are in the hamburger menu.
The composer is one compact row aligned to the top bar's content width, with the
speaker picker and conversation playback on the left of the text field and Send on the right. The speaker
picker opens a menu for persona and emotion selection.
Click the conversation title to rename it. A message's small **i** button
opens its pause settings. Its ellipsis button or right-click menu can edit,
insert before or after, or delete that message.
Each message also has its own **Play** button, which synthesizes and plays only
that message, including the final message marked **End of turn**. While its
audio is active, that message's control changes to **Stop**, so long message
playback can be interrupted. The composer
**Play/Stop** button controls the complete conversation. Clicking **Send**
adds a message with zero pause afterward; holding **Send** sets that message's
pause duration from the hold time, up to 60 seconds; a small live hint displays
the duration while holding. The pause remains editable through the message
editor. Stop pauses local playback immediately and asks the
gateway to cancel; the UI remains busy until a terminal status arrives because
native inference may need to return before cancellation completes.
**Save JSON** and **Load JSON** provide portable imports and
exports; **Save HTML** exports a readable transcript. The gateway defaults to
loopback and the browser configuration uses host ICE candidates only.

To preload a version 1 conversation JSON file when launching the tool, pass
`--conversation-file /path/to/conversation.json`. The page can import JSON into
a new saved conversation at any time. JSON includes a version, name, last edit
timestamp, default silence, and ordered messages. A message stores
`persona_id`, `emotion_id`, `text`, and optional `silence_ms`; `null` inherits
the conversation default. The gateway validates message size and timing, and
the page checks persona/profile IDs against the current server catalog before
playing.

## Add messages from another script

The gateway's local HTTP API appends one message to the currently selected
conversation. The browser checks the active conversation periodically, so
messages posted by another process appear in the open page and are already
persisted when the API responds.

```sh
  curl -X POST http://127.0.0.1:1221/api/current/messages \
  -H 'Content-Type: application/json' \
  -d '{"persona_id":"default","emotion_id":"neutral","text":"A message sent by another script."}'
```

The same endpoint can be called from Python's standard library:

```python
import json
from urllib.request import Request, urlopen

message = {
    "persona_id": "default",
    "emotion_id": "neutral",
    "text": "A message sent by another script.",
}
request = Request(
    "http://127.0.0.1:1221/api/current/messages",
    data=json.dumps(message).encode(),
    headers={"Content-Type": "application/json"},
    method="POST",
)
with urlopen(request) as response:
    conversation = json.load(response)
print(conversation["name"], conversation["last_edited"])
```

The message requires a catalog `persona_id`, `emotion_id`, and non-empty
`text`. `silence_ms` may be included to override the current conversation's
default. The response is the updated conversation, including its `id`, unique
`name`, and UTC `last_edited` timestamp. The endpoint returns an error when the
conversation reaches its 32-message limit or the message is invalid.

Other conversation routes are `GET /api/conversations` to list histories,
`POST /api/conversations` with `{"name":"…"}` to create one,
`GET /api/conversations/{id}` to read one, and
`POST /api/current/activate` with `{"id":"…"}` to select one. The page uses
these same routes. The active conversation is shared by this local gateway, so
the HTTP append endpoint follows the conversation most recently selected in
the page. Browser autosaves include the last edited timestamp; if an external
message arrives at the same time, the gateway rejects a stale overwrite and
the page merges appended messages before retrying the save.

## Prototype limits

- One conversation turn is active per browser peer at a time. After it
  completes, the same WebRTC data channel and AudioWorklet can play another
  conversation.
- The PCM FIFO preserves sample order across upstream turns. The gateway
  assigns one continuous WebRTC media timeline when frames leave the FIFO, so
  a newly initialized turn resampler cannot restart the shared FIFO's PTS clock.
- A conversation can contain up to 32 dialogue messages, with at most 48 KiB
  of text and 16 KiB per message. The inter-line pause defaults to 650 ms and
  can be set from 0 to 60000 ms. Per-message silence overrides that default;
  `null` inherits it. Each message is flushed as its own dialogue segment;
  persona/profile changes are sent as ordered WebSocket `profile` controls.
- The upstream server still enforces its own inference admission policy.
- Dialogue segments are fully generated by the server before their audio is
  sent. Text arrives as a caption before the associated segment's PCM frames.
- PCM blocks and captions share the ordered data channel. The AudioWorklet
  renders 24 kHz mono PCM16 as stereo output and changes the active message when
  its sample counter reaches the caption cue. Inserted silence is ordinary PCM
  and advances that same sample clock. At most 12,000 samples (500 ms) are
  unacknowledged, which applies backpressure to the upstream WebSocket reader.
- The gateway keeps the peer turn active until the AudioWorklet reports that
  its audio queue has drained,
  then sends the terminal status. This keeps the selected message and stop
  controls active while generated audio is still being delivered.
- `GET /api/server/revision` returns a SHA-256 revision plus current `/v1/info`
  and `/v1/catalog` payloads proxied from the configured server. It lets clients
  detect option/catalog changes without connecting to the server directly.
- Completed-turn WAV export captures the full PCM output in memory for download;
  long conversations can use substantial memory. The WAV container's 32-bit
  RIFF size fields also limit representable files to just under 4 GiB.
- Stop asks the upstream service to cancel the current turn. On normal
  completion the gateway sends `end`; `end` means all conversation input has
  been sent and does not interrupt work already queued. Stop uses `cancel` to
  discard queued work and request cooperative interruption. Native inference
  may continue until its current call returns; consult the cancellation
  contract in the WebSocket protocol guide.
- The prototype has no authentication, TLS setup, TURN service, origin policy,
  or public-network hardening. Keep it on loopback. Do not expose it on an
  untrusted network.
- The SQLite store is for this local development tool. The current-conversation
  pointer is shared across browser tabs and scripts using the same gateway.
- Browser autoplay policy, ICE across LANs/NATs, sustained playback continuity,
  cancellation timing, caption/audio synchronization, and latency have not
  received focused acceptance testing. This prototype does not establish
  production support.

## Focused connection verification

The original browser-offer signaling failed in Firefox 141 on Linux: its offer
contained only an mDNS `.local` candidate, which aiortc could not resolve
before it returned the answer. The gateway now offers first. A local headless
Firefox 141 check against the updated gateway reached `Connected to local
WebRTC gateway`, and the conversation control became enabled, confirming the
data channel opened. A separate local aiortc peer check reached `connected`.
Model-backed audio playback, Firefox audio-device output, and non-local
networking remain unverified.

## Dependencies and verification

The optional package set is declared in `tools/requirements-webrtc.txt` and is
separate from server runtime dependencies. The gateway's signaling and media
transport routes are described separately from the C++ service interface in
`docs/interface-reference.md`; they are not endpoints implemented by the C++
service.

Syntax check without installing optional dependencies:

```sh
python3 -m py_compile tools/webrtc-gateway.py
```

The browser player should be exercised with a valid local server and model
assets. Gateway logs report the expected and received PCM frame counts per
dialogue segment. The browser status also reports segment frame receipt and
whether the audio element is playing or waiting; these help separate server
generation from browser playback problems. Record reproducible audio-device,
timing, and network results here before treating any prototype behavior as
accepted.

Focused local checks on 2026-12-19, using the existing `tools/venv`, passed:

```sh
tools/venv/bin/python -m py_compile tools/webrtc-gateway.py
tools/venv/bin/python tools/webrtc-gateway.py --help
```

An in-process `aiohttp.test_utils` check with a temporary SQLite database
created the automatic current conversation, appended a message through
`POST /api/current/messages`, and confirmed it appeared in the conversation
list. Browser-side autosave and an external script updating an open browser
still need a live check.

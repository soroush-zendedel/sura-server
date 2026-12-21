# Finding the implementation

Start with the [requirements](../README.md) and [public headers](../include/sura-server/README.md).
The files below are private to the service.

| What you want to change | Start here |
| --- | --- |
| Accept connections, stop or restart | [main.cpp](main.cpp) |
| Options, environment, settings persistence | [config/config.cpp](config/config.cpp) |
| Initialize models and warm the cache | [server/startup.cpp](server/startup.cpp) |
| WAV validation and normalization | [audio/wav.cpp](audio/wav.cpp) |
| Profile discovery and transcript precedence | [persona/catalog.cpp](persona/catalog.cpp) |
| Cache identity, packing and storage | [persona/cache.cpp](persona/cache.cpp) |
| Exclusive cache refresh | [persona/refresh.cpp](persona/refresh.cpp) |
| HTTP routing and upgrades | [server/http_session.cpp](server/http_session.cpp) |
| Discovery and status payloads | [server/documents.cpp](server/documents.cpp) |
| Debug observers and snapshots | [server/debug.cpp](server/debug.cpp) |
| WebSocket JSON dispatch | [server/messages.cpp](server/messages.cpp) |
| Turn lifecycle and admission | [protocol_core.cpp](protocol_core.cpp) |
| Segment generation and ordered controls | [server/turn_executor.cpp](server/turn_executor.cpp) |
| Audio packet encoding | [protocol/audio_framing.cpp](protocol/audio_framing.cpp) |
| Output reservations, writes and cancellation | [server/websocket_session.cpp](server/websocket_session.cpp) |
| Native engine calls | [runtime.cpp](runtime.cpp) |

Read [session.hpp](server/session.hpp) for per-connection ownership and
[state.hpp](server/state.hpp) for process-wide state. A session spans several
translation units so handlers can share the same strand and lifetime.
Keep new engine calls behind the adapter. See the [vendored sources](../third_party/qwentts.cpp/README.md).

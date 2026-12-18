# Future MCP integration plan

## Status

Planning only. `sura-server` currently exposes a machine-readable HTTP API and
WebSocket synthesis protocol. It does not implement MCP, an MCP transport, or
MCP tools/resources. The authoritative supported API and acceptance criteria
remain in the [main README](../README.md); current HTTP schemas are in the
[interface and protocol guide](websocket-protocol.md).

## Goal

Allow MCP-capable clients to discover a running Sura inference service and use
its supported capabilities without duplicating protocol assumptions. Keep the
HTTP/WebSocket API as the stable service boundary. An MCP adapter should call
that API rather than loading models, reading persona files, or invoking
`qwentts.cpp` directly.

## Proposed discovery and mapping

- MCP server metadata should identify `sura-server`, its API/protocol version,
  readiness, and the HTTP base URL supplied by the administrator.
- A read-only resource should expose `/v1/info`; another should expose
  `/v1/catalog` and `/v1/models`. Keep transcripts and audio data out of
  discovery resources.
- Read-only tools may refresh health, info, models, and persona catalog data.
- A synthesis tool may adapt text and persona/emotion selection to the existing
  WebSocket protocol. It must preserve turn IDs, audio framing, queue limits,
  busy errors, and cancellation behavior.
- Return generated audio through MCP only after the transport and payload-size
  behavior have been verified with target clients. Do not silently buffer
  unbounded audio in the adapter.

## Security and deployment decisions

- Keep both API and MCP endpoints private to the configured Docker network by
  default. Do not add unauthenticated public exposure.
- Decide whether MCP is a separate adapter process or an optional listener in
  `sura-server`; prefer a separate adapter unless measured deployment needs
  justify another runtime mode.
- Define authentication, authorization, TLS termination, origin policy, and
  client identity before enabling remote or multi-user access.
- Treat server-local asset paths from `/v1/info` and `/v1/models` as diagnostic
  metadata. MCP tools must never use client-supplied paths to open arbitrary
  files.
- Keep model downloads explicit and outside synthesis tools.

## Implementation phases

1. Verify the MCP SDK and transport options current at implementation time.
2. Specify tool/resource schemas against the implemented HTTP responses and
   WebSocket protocol; version them independently from the TTS API.
3. Implement read-only discovery first, with bounded responses and integration
   checks against an actual MCP client.
4. Add synthesis only after validating streaming audio delivery, cancellation,
   busy handling, reconnects, and memory bounds end to end.
5. Document configuration, private networking, threat boundaries, and measured
   resource use in the main README and interface reference.

## Acceptance criteria

- An MCP client can discover a service from an explicitly configured base URL
  and distinguish live from ready state.
- MCP-reported options match `/v1/info`, `/v1/catalog`, and `/v1/models` with no
  separately maintained persona or model catalog.
- Unknown personas/emotions and unavailable profiles follow the HTTP API's
  documented errors and fallback rules.
- Streaming/cancellation behavior matches the WebSocket implementation, with
  bounded audio buffering and no post-cancellation audio.
- No model weights, voice recordings, transcripts, or conditioning cache are
  copied into MCP responses or logs.

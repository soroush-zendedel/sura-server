# `src`

This directory contains the project-owned C++ implementation. It exists to
keep service behavior, protocol state, native inference adaptation, and small
internal utilities in separately reviewable units.

- `server.cpp`: local HTTP and WebSocket service, personas, cache, and turn
  streaming.
- `runtime.cpp`: adapter around the pinned `qwentts.cpp` public C API.
- `protocol_core.cpp`: transport-independent turn bounds and inference
  admission.
- `sha256.hpp`: internal hashing helper for cache identity.

The server's public interfaces are in [`../include/sura-server/`](../include/sura-server/README.md).
The engine itself is vendored under [`../third_party/`](../third_party/README.md).

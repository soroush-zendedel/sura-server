# Public headers

This directory contains C++ interfaces consumed by the server implementation
and focused tests. Keep declarations and contracts here; place implementation
details in `src/`.

- [`sura-server/`](sura-server/README.md): project-owned server interfaces.
- `third_party/qwentts.cpp` headers are vendored engine interfaces and are
  documented with that pinned dependency.

The supported product behavior is defined in the [project README](../README.md).

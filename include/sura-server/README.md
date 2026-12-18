# `include/sura-server`

This directory holds the server's public C++ interfaces. It exists to keep
transport-independent protocol state and native engine adaptation separate
from their implementation.

- [`protocol_core.hpp`](protocol_core.hpp): turn bounds, admission, and
  protocol state declarations.
- [`runtime.hpp`](runtime.hpp): runtime configuration, conditioning data, and
  synthesis adapter declarations.

Implementations live in [`../../src/`](../../src/README.md). User-visible
contracts remain authoritative in the [project README](../../README.md) and
the [interface reference](../../docs/interface-reference.md).

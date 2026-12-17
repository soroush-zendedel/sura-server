# Vendored qwentts.cpp CPU inference core

This directory contains the CPU-only subset of the upstream
[`qwentts.cpp`](https://github.com/KoljaB/qwentts.cpp) project at revision
`b91bca43f9adc5df839161ce4c88b0f6743b27ff`.

The upstream license is retained in `LICENSE`. GPU backends, GPU build
instructions, unrelated upstream tools, demos, and test logs are not included
in this Sura server subset. GPU backends are disabled. The CPU BLAS backend is
enabled by default; set `SURA_ENABLE_BLAS=OFF` to build without it.

The paired CPU `ggml` source dependency is vendored in `ggml/`. Its pinned
revision and retained-file scope are documented in
[`ggml/README.md`](ggml/README.md). The engine can be built against this source;
the native runtime core is integrated, while the standalone WebSocket
`sura-server` application is still under development.

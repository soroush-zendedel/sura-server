# Vendored ggml CPU dependency

This tree contains the `ggml` source required by the CPU-only `qwentts.cpp`
integration in `sura-server`. It is pinned to commit
`c044c6f03892f9d5e98213b05f8afea1f8b0d3c9` from
https://github.com/ServeurpersoCom/ggml.

Only core ggml and CPU backend source is retained. Non-CPU backend source,
upstream examples, CI, developer scripts, and tests are excluded from this
vendored subset. Preserve `LICENSE` and `AUTHORS` with the source. The parent
qwentts CMake configuration forces non-CPU backends off.

`docs/gguf.md` is retained as the relevant GGUF format reference.

# Vendored ggml CPU dependency

This tree contains the `ggml` source required by the CPU-only `qwentts.cpp`
integration in `sura-server`. It is pinned to commit
`c044c6f03892f9d5e98213b05f8afea1f8b0d3c9` from
https://github.com/ServeurpersoCom/ggml.

Core ggml, the CPU backend, and the optional CPU BLAS backend source are
retained. The BLAS implementation lives in `src/ggml-blas/`, with its
registration header in `include/ggml-blas.h`. Non-CPU backend source, upstream
examples, CI, developer scripts, and tests are excluded from this vendored
subset. Preserve `LICENSE` and `AUTHORS` with the source. The parent qwentts
CMake configuration keeps BLAS off in ordinary builds. An isolated benchmark
build can enable it with `SURA_ENABLE_BLAS_BENCHMARK=ON` and select a vendor
through ggml's `GGML_BLAS_VENDOR`; the service remains CPU-only.

`docs/gguf.md` is retained as the relevant GGUF format reference.

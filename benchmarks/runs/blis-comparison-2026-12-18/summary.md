# blis-comparison-2026-12-18

Publication status is local-only. No download has been published.

| Backend/path | Workers | First audio runs 1 / 2 / 3 (s) | Median | Mean | Audio runs 1 / 2 / 3 |
| --- | ---: | --- | ---: | ---: | --- |
| CPU overlap | 3+3 | 2.154 / 2.173 / 2.190 | 2.173 | 2.172 | 1 · 2 · 3 |
| CPU overlap | 6+6 | 1.847 / 1.846 / 1.804 | 1.846 | 1.832 | 1 · 2 · 3 |
| CPU serialized | 3+3 | 2.193 / 2.186 / 2.145 | 2.186 | 2.175 | 1 · 2 · 3 |
| CPU serialized | 6+6 | 1.758 / 1.771 / 1.840 | 1.771 | 1.790 | 1 · 2 · 3 |
| OpenBLAS overlap | 3+3 | 2.462 / 2.445 / 2.399 | 2.445 | 2.435 | 1 · 2 · 3 |
| OpenBLAS overlap | 6+6 | 2.733 / 2.780 / 2.938 | 2.780 | 2.817 | 1 · 2 · 3 |
| oneMKL overlap | 3+3 | 3.321 / 3.305 / 3.224 | 3.305 | 3.283 | 1 · 2 · 3 |
| oneMKL overlap | 6+6 | 3.240 / 3.166 / 3.255 | 3.240 | 3.220 | 1 · 2 · 3 |
| BLIS overlap | 3+3 | 2.614 / 2.715 / 2.695 | 2.695 | 2.675 | 1 · 2 · 3 |
| BLIS overlap | 6+6 | 2.721 / 2.672 / 2.660 | 2.672 | 2.684 | 1 · 2 · 3 |

See the [benchmark overview](../../../docs/backend-benchmarks.md) and
[bundle procedure](../../README.md) for measurement context and local exports.

The manifest inventories 30 local WAVs with checksums.
Recordings and raw logs are excluded from Git. Input text and numeric data
are included where available. Unknown legacy settings remain unrecorded.

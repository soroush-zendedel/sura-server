# repeated-long-text

Publication status is local-only. No download has been published.

| Backend/path | Workers | Run 1 (s) | Run 2 (s) | Run 3 (s) | Median (s) | Mean (s) | Audio runs 1 / 2 / 3 |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | --- |
| CPU overlap | 3+3 | 2.289 | 2.193 | 2.194 | 2.194 | 2.225 | WAV 1 · WAV 2 · WAV 3 |
| CPU overlap | 6+6 | 1.933 | 1.880 | 1.838 | 1.880 | 1.884 | WAV 1 · WAV 2 · WAV 3 |
| CPU serialized | 3+3 | 2.181 | 2.203 | 2.215 | 2.203 | 2.200 | WAV 1 · WAV 2 · WAV 3 |
| CPU serialized | 6+6 | 1.763 | 1.779 | 1.785 | 1.779 | 1.776 | WAV 1 · WAV 2 · WAV 3 |
| OpenBLAS overlap, BLAS threads=1 | 3+3 | 2.489 | 2.442 | 2.464 | 2.464 | 2.465 | WAV 1 · WAV 2 · WAV 3 |
| OpenBLAS overlap, BLAS threads=1 | 6+6 | 2.838 | 2.828 | 2.764 | 2.828 | 2.810 | WAV 1 · WAV 2 · WAV 3 |
| oneMKL overlap | 3+3 | 3.301 | 3.196 | 3.180 | 3.196 | 3.226 | WAV 1 · WAV 2 · WAV 3 |
| oneMKL overlap | 6+6 | 3.254 | 3.174 | 3.165 | 3.174 | 3.198 | WAV 1 · WAV 2 · WAV 3 |

See the [benchmark overview](../../../docs/backend-benchmarks.md) and
[bundle procedure](../../README.md) for measurement context and local exports.

The manifest inventories 24 local WAVs with checksums.
Recordings and raw logs are excluded from Git. Input text and numeric data
are included where available. Unknown legacy settings remain unrecorded.

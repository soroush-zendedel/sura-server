# Dependencies and distribution review

The [README](../../README.md) records exact engine revisions and scope.
See [build prerequisites](../build-and-packaging.md) for installation and
[asset operations](../asset-operations.md) for model and voice handling.

| Component | Role | Review location |
| --- | --- | --- |
| CMake, C++17 toolchain and Ninja | Native build and optional presets | [CMake configuration](../../CMakeLists.txt) |
| Boost.System and Boost.JSON 1.75 or later, Asio and Beast | Transport and serialization | Installed Boost package notices |
| qwentts.cpp | Native model API | [MIT notice](../../third_party/qwentts.cpp/LICENSE) |
| ggml | CPU inference kernels | [MIT notice](../../third_party/qwentts.cpp/ggml/LICENSE) |
| Optional BLAS provider | CPU math acceleration | Selected provider package and linked library notices |
| Default neutral WAV | Licensed reference voice | [Recording terms](../../personas/default/LICENSE.md) |
| Python tooling | Acceptance, benchmarks, quality and optional gateway | [Developer tools](../../tools/requirements-quality.txt) and [gateway dependencies](../../tools/requirements-webrtc.txt) |

When changing a pin, record its revision, license and verification. Inspect
the libraries linked into the actual build, especially the BLAS provider.
Keep model licenses with any separately selected weights. Project-owned code uses [Apache-2.0](../../LICENSE). See the
[distribution notice](../../NOTICE) for the separate dependency and voice terms. This inventory does not grant distribution rights.

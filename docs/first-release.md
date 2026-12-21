# First native source release

The first candidate is a Linux C++ source preview. The
[README](../README.md) defines supported behavior. This guide describes
preparation and verification. No version, tag, repository URL or publication
date has been assigned.

## Included scope

The candidate includes the native server, pinned CPU engine, source licenses,
bundled neutral voice with its separate terms, model-free tests, developer
tools and benchmark metadata. Models must be provisioned explicitly.
Docker and Compose remain placeholders. A container image, prebuilt Linux distribution,
public hosted service and full Sura-client integration are outside this
candidate's implemented scope. Rust is preserved on its experiment branch.

Project-owned code uses [Apache-2.0](../LICENSE). The [notice](../NOTICE),
vendored licenses and voice terms must travel with distributed source.

## Prepare a source archive

Commit the reviewed candidate first. This tool exports the selected committed
revision, including its committed licenses. It excludes uncommitted edits,
ignored files and Git metadata. Always record the exported commit ID.

```sh
python3 tools/source-archive.py --ref HEAD --output build/dist/sura-server-source.tar.gz
python3 tools/source-archive.py --verify-only --output build/dist/sura-server-source.tar.gz
```

The exporter validates required licenses and rejects generated binaries,
weights, local configuration, private recordings, assistant/cloud directories,
Rust experiment files and archive links. It writes a SHA-256 sidecar and
refuses to overwrite existing files. It does not publish anything.

Build an extracted archive in a fresh directory, following
[CONTRIBUTING](../CONTRIBUTING.md). Use the bundled voice for model-free checks.

```sh
cmake --preset release
cmake --build --preset release
ctest --preset release --output-on-failure
python3 tests/test-benchmark-bundle.py
build/release/sura-server --help
```

The Markdown link checker uses Git's source inventory and runs in a checkout.
It is also exercised by CI. Benchmark full archives are separately prepared
through the [benchmark catalog](../benchmarks/README.md). Their recordings
are intentionally absent from the source archive.

## Merge and publication status

The local default branch is named `master`. It is an ancestor of
`maintenance/developer-experience`, so a fast-forward is possible. No GitHub
remote is configured in this checkout. Hosted checks have not been observed.

Before merging, review the candidate diff and verification record and confirm
the target branch. A merge decision does not publish a release. Before public
publication, configure the intended repository, observe hosted checks, choose
the version/tag and review release contents and recording provenance.
Preserve the Rust branch independently.

The parent repository's release contract governs its publication workflow.
This native source exporter neither publishes Python packages nor replaces
that contract. Any publication must follow the applicable repository release
process.

## Local readiness record

The extracted committed native source candidate built with GCC 13.3.0 on
the development host. All six CTest checks passed from that extracted build.
The source archive includes Apache-2.0, NOTICE, both vendored MIT licenses
and the selected default voice with its separate license. The server help
command ran successfully.

Six benchmark-export tests and three source-archive tests passed. Python
lint, scoped Markdown checks, project C++ formatting and source-document links
were checked. A local absolute model-directory symlink was removed from
version control without removing the model files. Raw recordings, weights,
credentials, local assistant state, builds and the Rust implementation are
excluded from the native archive.

The CI workflow now builds and tests an extracted source archive. Hosted
execution remains unverified because no GitHub remote is configured.
Docker/Compose remain placeholders. No release version or tag was chosen.
The native source preview is the candidate for merge review. This record
does not claim completion of the planned Docker product or a public release.

The current source tree additionally provides a tested per-user installer
for an already-built native executable, first-run setup, offline default
persona provisioning, explicit model download and cache/configuration reset.
See the [Linux guide](linux-launcher.md). This is separate from the pending
portable binary archive and hosted binary-release workflow.

The user installer was also exercised locally using the existing Release
build. The installed command resolved through `~/.local/bin`, ggml resolved
from the installation's own library directory, and a real model-backed startup
reported readiness and seed 42. The default persona was installed locally
without network transfers. Model-download prompt tests use fixtures to avoid
duplicating the large weights. Existing real weights passed pinned checksums.

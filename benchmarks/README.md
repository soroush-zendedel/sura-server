# Benchmark bundles

Source summaries, input text, numeric results and checksum inventories live
under `runs/`. The [benchmark overview](../docs/backend-benchmarks.md) records
measurement context and comparisons. This directory owns artifact layout and
portable exports. Product requirements remain in the [project README](../README.md).

Each run keeps `summary.md`, `manifest.json`, input and numeric data in Git.
Local `audio/`, `logs/` and `report.md` sit alongside them and remain ignored.
The portable report uses relative links to the recordings in the same bundle.
A source summary links to published downloads only after publication. Until
then it explicitly records local-only availability.

## Available source summaries

- [blis-comparison-2026-12-18](runs/blis-comparison-2026-12-18/summary.md)
- [blis-serialized-2026-12-18](runs/blis-serialized-2026-12-18/summary.md)
- [compiler-overlap-2026-12-21](runs/compiler-overlap-2026-12-21/summary.md)
- [onemkl-serialized-2026-12-18](runs/onemkl-serialized-2026-12-18/summary.md)
- [openblas-serialized-2026-12-18](runs/openblas-serialized-2026-12-18/summary.md)
- [repeated-long-text](runs/repeated-long-text/summary.md)
- [rust-cpp-long-seed42](runs/rust-cpp-long-seed42/summary.md)

## Verify and export locally

```sh
python3 tools/benchmark-bundle.py verify benchmarks/runs/compiler-overlap-2026-12-21
python3 tools/benchmark-bundle.py export benchmarks/runs/compiler-overlap-2026-12-21 \
  --archive benchmarks/archives/compiler-overlap-2026-12-21.zip
```

Export requires the local report and every manifest artifact. A clean source
checkout has metadata only and cannot reconstruct recordings from checksums.
The exporter refuses missing or changed artifacts, unsafe paths, symlinks,
broken portable links and overwriting archives. It verifies the ZIP and writes
a SHA-256 sidecar. Extract the archive and open its `report.md`. WAV playback
depends on the viewer.

Archives contain only inventoried artifacts, the portable report and manifest.
Raw logs, model weights, executables, private persona assets and local build
metadata are excluded. Recording inventories are not evidence of permission
to publish. Review voice provenance, redistribution terms and the report
before external publication. Nothing is uploaded by these tools.

## New measurements and existing evidence

For new runs, select a backend and execution mode explicitly. Write raw results
under `benchmarks/work/<run-id>/`, then curate `runs/<run-id>/` with its input,
numeric results, manifest, report and recordings. Record source revision,
compiler, hardware, models, voice, seed, thread budget, timing boundaries and
warmup policy. Mark unknown values explicitly. Preserve completed samples
and use a new run ID when inputs or the measurement method change.

Historical artifacts were copied into these bundles without regenerating
speech. Original `outputs/` directories are preserved for provenance and
existing local workflows. Ordinary playback output continues using `outputs/`.
Warmups and unreferenced legacy runs remain there. Nonbenchmark Sura recordings
remain local and are not included in the exported benchmark bundles.

## Publication

No release download URLs are configured yet. A future benchmark archive may
be attached to a chosen release after review, then its actual URL and archive
checksum can be added to the source summary. Source hosting alone does not
make ignored audio available. Publication remains subject to the repository
release contract. Local export does not publish a release.

## Verification record

The migration copied 102 existing benchmark WAVs into seven local bundles.
It did not regenerate speech or remove original recordings. Seven ZIP
archives were exported, extracted into temporary directories and verified
against their manifests and relative report links. The archives occupy
about 109 MiB locally and are ignored by Git.

Six focused tests cover portable ZIP structure, overwrite refusal, missing
or changed recordings, broken report links, path traversal, symlinks and
source links targeting ignored audio. Run them with
`python3 tests/test-benchmark-bundle.py`. The source Markdown link check
also passed after the output links were replaced. Native runtime code was
unchanged.

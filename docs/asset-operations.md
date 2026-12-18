# Asset operations

This guide records implemented asset setup behavior and remaining work. Product
requirements and acceptance criteria remain authoritative in the
[main README](../README.md); current server CLI behavior is in the
[interface reference](interface-reference.md).

## Explicit download: supported 0.6B Base Q4_K_M pair

Downloads are never performed by ordinary server startup. To explicitly fetch
the supported talker and codec pair into a persistent directory, run:

```sh
tools/download-default-model.sh --models-dir /app/models
```

The downloader is pinned to Hugging Face repository
[`Serveurperso/Qwen3-TTS-GGUF`](https://huggingface.co/Serveurperso/Qwen3-TTS-GGUF)
at commit `b7ee2e8c7459c3bea99da23e3d178125a7d1713c`. The repository identifies
its model files as Apache-2.0 licensed. The exact downloaded files and
integrity checks are:

| File | Expected bytes | SHA-256 |
| --- | ---: | --- |
| `qwen-talker-0.6b-base-Q4_K_M.gguf` | 628905056 | `4b468ec7b1f62b90ef4ca316c0aa57deadfd54b2cf9651703ea753cedaf04226` |
| `qwen-tokenizer-12hz-Q4_K_M.gguf` | 254974752 | `cf3788b4d50aaa665fb6e57c170396aae03a3555fea52d2b5d0cda902d658039` |

The tool downloads one file at a time to a sibling `.partial` file, supports
HTTP range resume, checks exact size, SHA-256, and GGUF magic, and only then
renames it to the final name. A failed transfer remains recoverable. A
pre-existing final file must match all pinned values or the tool stops without
overwriting it. The default destination is `./models`; pass an explicit path
for a Docker named-volume mount or another persistent location. When run from
this project with the default destination, it also reuses the established
`../../models/Qwen3-TTS-0.6B-GGUF` pair if present. If the exact
pair already exists directly in that directory or in its
`Qwen3-TTS-0.6B-GGUF/` child, the script verifies and reuses it without network
access. Server startup performs local discovery only; it never invokes the
downloader.

To start the service with these files, pass both paths explicitly, or let the
service discover the supported pair under `/app/models`, `./models`, or
`../../models` during local development:

```sh
./build/sura-server --talker /app/models/qwen-talker-0.6b-base-Q4_K_M.gguf \
  --codec /app/models/qwen-tokenizer-12hz-Q4_K_M.gguf \
  --persona-wav /app/personas/default/neutral.wav
```

## Persona catalog and transcript layout

The server reads `catalog.json` from `--personas-dir` (default
`/app/personas`) and uses its `emotion_ids` list to validate requested
`emotion_id` values and persona WAV stems. Local development also checks
`./personas` when the default path is absent. Persona IDs are immediate child
directory names; each persona directory must contain `neutral.wav`.
Additional profile WAVs are selected by their basename:

```text
/app/personas/
  catalog.json             # shared emotion ID catalog
  default/
    neutral.wav
    reference_texts.json    # optional map from WAV stem to transcript
    neutral.txt             # optional per-WAV transcript alternative
    calm.wav
  studio/
    neutral.wav
```

Each persona's optional `reference_texts.json` is an object keyed by WAV stem,
for example `{"neutral":"words spoken in neutral.wav","calm":"words spoken in calm.wav"}`.
Each value must be a string no longer than 16 KiB. For a profile without a
manifest entry, an optional sibling `.txt` file supplies its transcript. If
both exist for the same profile, the JSON entry takes precedence. Transcripts
are passed to qwentts.cpp's Base-model reference-text path and are never
written into the conditioning cache or logged. Unknown catalog emotions return
`unknown_profile`; a known catalog emotion missing from a persona falls back to
`neutral.wav` under the configured default persona ID. Unknown persona IDs
return `unknown_persona`.

The existing WAV reader still accepts only mono 24 kHz PCM16 WAV files up to
20 MiB; downmixing and resampling remain open. User personas extend the
discovered directory tree. Keep recordings and transcripts out of source
archives and images unless explicitly selected.

For local persona assets in another WAV format, retain the original outside
the active persona root, convert from that retained file into a separate
temporary destination, verify the result, then move the converted file into
the catalog. Do not write FFmpeg output through a symlink to the input.
Example conversion for a mono or multichannel source is:

```sh
ffmpeg -nostdin -hide_banner -loglevel error -i "$SOURCE_WAV" \
  -map 0:a:0 -vn -ac 1 -ar 24000 -c:a pcm_s16le "$TEMP_SUPPORTED_WAV"
```

This changes the sample rate to 24 kHz, downmixes to mono, and writes signed
16-bit PCM. Keep the matching stem in `reference_texts.json` so the server can
use the transcript with cached speaker and RVQ conditioning.

## Conditioning cache

The persistent cache defaults to `cache/conditioning` relative to the process
working directory (`/app/cache/conditioning` in the container layout) and can
be changed with `--cache-dir`. Entries use the established three-file format:
`.spk` is the raw float32 speaker embedding, `.rvq` is the headerless LSB-first
11-bit packed code stream, and `.json` records the persona/profile, source WAV,
and cache key. The key is SHA-256 over the source WAV hash/signature, talker and
codec path/size/mtime signatures, qwentts.cpp version, codebook count, and cache
version. Entries are stored with owner-only permissions; raw recordings and
transcripts are not copied into the cache. Corrupt or stale entries are
regenerated. Files are staged and renamed into place. A cache read or write
problem does not prevent extraction from the WAV; write failure does not fail
server readiness or synthesis. The cache is local runtime data and is ignored
by Git.

Conditioning is prepared eagerly at startup for every discovered WAV profile:
the server reuses a valid persisted entry or extracts and saves a missing or
invalid one before reporting ready. During synthesis, the selected profile's
in-memory conditioning is used; requests do not reopen the WAV or regenerate
conditioning. New WAV files are discovered through `POST /v1/cache/refresh`,
which rescans the persona tree and force-regenerates conditioning for every
profile. The asynchronous refresh is rejected with `409 busy` while a synthesis
turn or another refresh owns the inference admission gate. Poll
`GET /v1/cache/status` for profile progress and completion. A failed refresh
leaves the previously loaded persona catalog active; a successful refresh
atomically replaces the in-memory catalog after all profiles have been loaded
and cached.

## Verification state

On 2026-12-18, the Release `sura-server` target compiled and a live local
WebSocket turn used the Sura `cheerful`, `sadness`, and `excited` profiles.
The focused client is documented in
[`tools/README.md`](../tools/README.md#test-ordered-persona-and-emotion-changes).
The check used the actual `reference_texts.json`; the server log confirmed ICL
reference codes for each selected emotion, and the client verified ordered
profile events, continuous frame sequences, and turn completion. It generated
combined and per-profile WAVs in
[`outputs/profile-switching/sura-2026-12-18/transcript-icl-cpu/`](../outputs/profile-switching/sura-2026-12-18/transcript-icl-cpu/).
The startup pass wrote 26 `.spk`/`.rvq` entries (25 Sura profiles plus the
default neutral profile), then reused them on the next start. `anxious` is the
one Sura emotion without a transcript and uses speaker-only conditioning.

Twenty-one unsupported Sura originals were retained in a local quarantine
outside the active persona root; their replacements are mono 24 kHz PCM16.
Four Sura profiles already had been converted during the preceding test pass,
so their prior WAV source versions were unavailable to include in that
quarantine. Other local recordings remain excluded from source packaging.

Keep user recordings and transcripts outside source archives and container
images. Store downloaded weights, persona files, and any future conditioning
cache in persistent runtime storage.

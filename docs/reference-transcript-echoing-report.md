# Reference-transcript echoing investigation

This report records why generated speech can contain words absent from the
client's requested text and the comparison of speaker-only and ICL conditioning
on the default/Sura conversation. Product requirements remain in the
[main README](../README.md); current transcript and conditioning behavior is
described in the [asset operations guide](asset-operations.md).

## Finding

The client sends the conversation lines in the scenario script, but Qwen can
also speak material from a voice profile's reference transcript. The strongest
observed example is the phrase “we actually pulled it off”: it appears in the
Sura `excited` reference transcript and is absent from the requested line for
that segment. This points to reference-text leakage from the native in-context
learning (ICL) prompt, rather than extra text being sent by the WebSocket
client or appended from an old output file.

The second extra passage reported during listening was not supplied verbatim,
so this report cannot map it to a particular transcript. The default persona
also has a transcript unrelated to the story, which is another plausible
source of echoed material.

## Trace from script to model prompt

For a selected persona/emotion profile, the server stores its transcript with
its speaker embedding and reference RVQ codes. The turn worker passes the
selected profile's transcript and conditioning to the runtime for each text
segment. When a transcript and reference codes are both available,
`NativeRuntime` supplies both to the native API; this selects the ICL path.

In the pinned `qwentts.cpp` prompt builder, ICL reference text is encoded as an
assistant utterance followed by a new assistant turn. It is part of the model's
text prompt, alongside the requested utterance, rather than passive cache
metadata. See [`prompt-builder.h`](../third_party/qwentts.cpp/src/prompt-builder.h)
and the adapter in [`runtime.cpp`](../src/runtime.cpp).

The observed matching text is direct:

- Scenario segment 10 requests Sura's `excited` profile with: “Really? Oh,
  that's wonderful! Milo, did you hear that? Your family's coming!”
- The `excited` entry in Sura's
  [`reference_texts.json`](../personas/sura/reference_texts.json) says:
  “Wait, seriously? We actually pulled it off, and after everything that
  almost went wrong, it finally worked exactly the way we hoped it would!”
- The reported extra phrase “we actually pulled it off” is present in that
  reference transcript and not in the requested segment.

The `default` persona uses a sibling [`neutral.txt`](../personas/default/neutral.txt)
transcript about a voice-cloning benchmark. That unrelated text is also passed
as ICL text on default-neutral segments and could cause unrelated words to be
spoken there.

## Reproducible run checks

Two current-source OpenBLAS runs used the same conversation script, model pair,
profile references, requested lines, and 650 ms pauses. Each used a fresh
conditioning cache and a separate output directory:

| Mode | Output | Audio duration | Verification |
| --- | --- | ---: | --- |
| `speaker_only` | [`default-sura-conversation-openblas-speaker-only`](../outputs/default-sura-conversation-openblas-speaker-only/) | 93.64 s | Metadata reports `backend=blas`, `reference_conditioning=speaker_only`; 11 profile changes, 12 silences, contiguous audio, `turn_complete`. |
| `icl` | [`default-sura-conversation-openblas-icl`](../outputs/default-sura-conversation-openblas-icl/) | 101.40 s | Metadata reports `backend=blas`, `reference_conditioning=icl`; 11 profile changes, 12 silences, contiguous audio, `turn_complete`. |

The recorded metadata proves which mode ran and that the client sent the
expected ordered segments. It does not measure speech content or naturalness.

## Listening result (user-reported)

After listening to both generated samples, the user reported that the
speaker-only output sounded “amazingly better”; ICL made sentences match the
reference wording and made the conversation sound artificial. This is a
subjective listening result, distinct from the reproducible metadata checks
above. It supports keeping `speaker_only` as the default and `icl` as an
explicit option for cases where closer reference matching is preferred.

## Resolution and remaining checks

Do not silently remove or rewrite reference transcripts: ICL uses the matching
transcript to align the reference speech with its RVQ codes. A transcript that

1. **Speaker-only by default.** The server omits reference codes and text while
   retaining the speaker embedding. ICL remains available by explicit server
   configuration (`--reference-conditioning icl`).
2. **Curate reference recordings and transcripts together.** If the reference
   WAV is deliberately changed to a short, suitable utterance, its exact
   transcript can be updated to match. Do not edit only the text while keeping
   the old WAV.
3. **Review a native prompt or decoding change.** The prompt builder belongs
   to the pinned vendored engine. First determine whether the reference-text
   echo can be reduced without breaking ICL alignment and streaming. Keep any
   proposed engine change separate for review, consistent with the project
   boundary in the README.
4. **Build an acceptance check for speech content.** Use a fixed set of
   profiles and requests, transcribe generated WAVs with a documented ASR
   model/version, and compare the recognized words with both the requested
   text and each selected reference transcript. Include listening checks since
   ASR can miss or misrecognize short phrases.

For the default persona, replace the benchmark-style neutral recording and
transcript with a suitable licensed voice sample and its exact transcript if
that text is not intended as a possible spoken continuation.

## Current status

The source trace and comparative listening support the speaker-only default.
The conversation test client now checks the active conditioning mode in
`/v1/info`, so a stale server binary that omits the field is rejected. ICL
remains an opt-in tradeoff. Automated ASR or a documented content comparison
has not been run; the listening conclusion is user-reported.

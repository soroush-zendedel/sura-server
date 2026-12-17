# GGUF files used by `sura-server`

This reference describes GGUF as it matters to the CPU-only
`qwentts.cpp` integration in `sura-server`. GGUF is the binary model format
read by `ggml`; it stores model metadata and tensors for inference. The format
is extensible, and a filename alone is not proof that a file is compatible
with a particular model runtime.

The vendored `ggml` source is a CPU-focused subset. Its public format
declarations are in [`include/gguf.h`](../include/gguf.h), while tensor types
and quantization definitions are in [`include/ggml.h`](../include/ggml.h).
Those headers and the pinned runtime source are authoritative when this note
differs from implementation details.

## Sura model pair

The current `sura-server` target uses two separate GGUF files:

1. **Talker GGUF:** Qwen3-TTS Base Talker weights and associated Talker/Code
   Predictor metadata.
2. **Tokenizer/codec GGUF:** Qwen3-TTS 12 Hz audio tokenizer and decoder
   weights.

The files must be a compatible pair supported by the pinned `qwentts.cpp`
revision. `sura-server` must validate both paths and rely on the runtime to
validate architecture metadata, tensor names, shapes, and supported tensor
types. Do not select files by a loose filename glob when multiple candidates
exist; require explicit selection or a deterministic, documented selection
rule.

The GGUF files contain tensors and metadata, but the Qwen inference pipeline
still requires both companion files and the native runtime. A single GGUF
does not replace the tokenizer/codec file or `qwentts.cpp`.

## What a GGUF contains

A GGUF file has a header, metadata key/value entries, a tensor directory, and
aligned tensor data. Metadata describes the model architecture, dimensions,
tokenizer/configuration information, and tensor encodings. Tensor directory
entries identify tensor names, dimensions, data types, and offsets into the
tensor data area.

GGUF is designed for predictable loading and memory mapping. Metadata and
tensor offsets have specified alignment rules. Readers must use the declared
metadata and tensor descriptions; they should not infer file structure from
filename conventions.

## Quantization and CPU compatibility

GGUF can store tensors in multiple floating-point and quantized types. The
CPU runtime only supports the tensor types implemented by its pinned `ggml`
CPU kernels and the Qwen pipeline. A file being syntactically valid GGUF does
not guarantee the runtime can load every tensor type it contains.

Use the model quantization recommended and verified for the pinned
`qwentts.cpp` build. Preserve sensitive codec/codebook, projection, and voice
conditioning tensors at the precision required by the model conversion
workflow. Do not add a quantizer or conversion workflow to `sura-server` unless
it is separately required and validated.

## File naming and selection

Upstream model repositories commonly include model size, mode, and quantization
in GGUF filenames. Naming is useful to people but is not a robust compatibility
API. `sura-server` configuration and model discovery must ultimately identify
an explicit talker/codec pair and validate the files with the native runtime.

Recommended operational layout:

```text
/app/models/
  qwen-talker-<supported-variant>.gguf
  qwen-tokenizer-12hz-<compatible-variant>.gguf
```

Keep large weights in the persistent Docker `models` volume. Downloads must
use a pinned Hugging Face repository/revision and exact file names; verify
completed downloads before reporting the model as usable. Normal server
startup should not trigger an implicit model download.

## CPU-only scope

GGUF is a file format, not a hardware backend. This project builds and runs
the CPU backend only. Model loading, tensor support, quantization behavior,
and synthesis output must be verified against the pinned `qwentts.cpp` and
`ggml` revisions. GPU backend source and deployment are outside this subset's
scope.

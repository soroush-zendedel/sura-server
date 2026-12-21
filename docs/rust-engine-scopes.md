# Future Rust inference engine scopes

**Status — paused proposal.** Neither scope is implemented or scheduled.
Active feature development continues on the stable C++ branch
`maintenance/developer-experience`. The tested Rust service is preserved on
`experiment/rust-server`. The [project README](../README.md) remains
authoritative for product requirements. This document describes future
experiments and does not change supported runtime behavior.

## Evidence and boundary

The Rust server experiment replaced transport, turn control and ownership
around the existing native Qwen engine. It did not replace inference.
Its seed-42 comparison used the earlier full garden passage, identical models,
neutral voice and Clang-built native libraries. All 18 measured turns
produced identical PCM. Median turn times were 33.48 seconds for C++ and
33.83 seconds for Rust on the recorded host.

The experiment branch contains the detailed report, raw measurement driver
and implemented Rust service. Generated audio and logs remain local ignored
files. The stable C++ branch retains its existing runtime and requirements.

Renaming or translating `qwen.cpp` alone would replace an entry-point and
context-management layer. The pinned engine also contains
`pipeline-tts.cpp`, `pipeline-codec.cpp`, model graphs, tokenization,
sampling, speaker conditioning and codec components. A proposed Rust module
must define how much of that implementation it owns. The filename and module
layout remain open.

Neither scope promises better speech or faster inference. Language changes
can change execution costs and numerical results. Assess quality with
matched inputs, waveform checks and listening, and performance with recorded
hardware, settings and timing boundaries.

## Scope A — Rust Qwen implementation backed by ggml

Rust would own model orchestration and the Qwen model implementation while
retaining native ggml tensor execution. The initial prototype may keep selected
C++ components behind an explicit interface, but every retained component
must be listed. Calling the entire existing Qwen C API from Rust remains the
current server experiment and does not demonstrate this scope.

### Intended ownership

- Rust manages model configuration, tensor names and shapes, tokenizer and
  prompt assembly, voice-conditioning lifetimes, decode state, KV caches,
  sampling and generation control as each component is ported.
- ggml supplies CPU tensor storage, graph execution, quantized operations and
  compatible GGUF loading primitives through audited bindings.
- The speaker encoder and audio codec move in separately verified stages.
  Until ported, their native implementations must be identified in reports.
- The service continues using its tested bounded queues, turn identifiers,
  admission and cancellation contract. Native handles stay with their owning
  inference worker.

### Suggested experiment phases

1. Map the pinned call graph and record which tensors and components each
   layer owns. Define a narrow Rust/ggml interface, ownership rules and
   structure-layout checks against the pinned headers.
2. Port one isolated deterministic component, such as prompt construction
   or sampling from fixed logits. Compare outputs and seed/RNG behavior
   against native fixtures before connecting it to generation.
3. Implement talker and code-predictor execution through ggml. Compare tensor
   shapes, intermediate values, generated token sequences and cache behavior.
4. Port or explicitly retain speaker conditioning and codec execution.
   Demonstrate one complete seeded utterance before expanding supported models.
5. Connect the Rust model implementation to the server worker and repeat
   cancellation, output pressure, disconnect and shutdown checks.
6. Run the same long-text paired comparison against the preserved C++ baseline.

Each phase should have a focused acceptance check before the next begins.
Exact ggml binding choice, retained components, model coverage and numerical
tolerances are open decisions.

### Acceptance and risks

Use identical GGUF weights, tokenizer assets, voice samples, seed, sampling
settings and text segmentation. Check intermediate tensors and code tokens
before interpreting decoded waveform differences. Document operation-order
and RNG differences. Apply bounded allocations and explicit ownership to
every FFI object, callback and graph buffer.

Measure first audio, end-to-end RTF, throughput with one admitted turn,
startup/conditioning and peak memory. Include repeatability within each
implementation and paired listening WAVs. Investigate divergences before
making a quality claim.

This scope preserves ggml's kernels and supported quantization machinery.
The main risks are FFI lifetime errors, model-graph mistakes, tokenizer/RNG
mismatches and tracking changes in the pinned native interfaces. It is a
substantial model implementation project even with native tensor execution.

## Scope B — Fully Rust CPU inference stack

Rust would replace the Qwen implementation and the native tensor execution
path used for inference. If the milestone still calls ggml or C++ model/codec
code, describe it as an intermediate stage. A fully Rust claim requires an
audit of the runtime dependency tree and loaded native libraries.

### Intended ownership

- GGUF parsing and supported quantization decoding.
- CPU tensor storage, graph scheduling, matrix operations and the operations
  required by the selected talker, code predictor, speaker encoder and codec.
- Tokenization, prompt assembly, sampling, decode/KV state and conditioning.
- Audio encoding/decoding, streaming state and PCM conversion.
- Thread budgets, memory reuse, cancellation and server integration.

Whether an established Rust tensor library meets the required GGUF,
quantization, operation and streaming behavior is an open research question.
Selecting a library requires an operation-by-operation compatibility check.
Do not convert model formats or add GPU support as part of this CPU experiment.

### Suggested experiment phases

1. Inventory required operations, quantization types, layouts and numerical
   behavior for one pinned model pair. Define model and hardware coverage.
2. Evaluate candidate Rust libraries against small verified fixtures. Record
   unsupported operations, copies, allocations and native dependencies.
3. Implement missing GGUF and quantization support, then validate individual
   operators against native reference outputs.
4. Demonstrate one model stage, with intermediate tensor comparisons and
   measured memory/thread budgets.
5. Complete speaker conditioning, talker, code prediction and the codec.
   Preserve codec state and boundaries across streaming chunks.
6. Generate seeded speech and investigate the first divergence from the C++
   reference at each stage. Bit-identical PCM may require matching arithmetic
   and RNG behavior. Tolerances need explicit justification before acceptance.
7. Integrate with the service and repeat functional, cancellation, recovery,
   shutdown and controlled performance checks.

### Acceptance and risks

Require a complete utterance and streaming turns using the selected GGUF
model pair, finite samples, valid PCM framing, bounded memory and configured
physical-core budgets. Preserve cancellation fencing even when expensive
operators take time to stop. Report the observed worst cancellation delay.

Use a separate correctness reference for each operator and model stage.
Measure on the same recorded CPU with matching seed 42 and long text,
then expand prompts and voices only after the initial comparison passes.
Use blinded listening to assess repeated differences. A changed waveform
alone does not establish a quality improvement.

This scope includes maintaining numerical kernels, quantization compatibility
and codec correctness in addition to the model implementation. Its scope and
risk exceed scope A. Schedule, staffing, library choices and acceptable
performance thresholds remain open. No implementation-time estimate is
established.

## Resuming later

Preserve the C++ baseline, the Rust server checkpoint, pinned native sources
and the existing benchmark procedure. When resuming, choose one scope and one
phase explicitly. Record the chosen boundary and unresolved questions before
coding. Keep changes in an experimental branch and keep the vendored
`qwentts.cpp` sources unchanged during planning.

The existing [Rust server plan](rust-server-experiment.md) provides the
transport experiment context. Its implementation and completed comparison
are preserved on `experiment/rust-server`. No engine rewrite is needed
for continued C++ feature development.

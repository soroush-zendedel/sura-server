#!/bin/bash

set -eu

script_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
cd "$script_dir"

talker=../models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf
codec=../models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf

# RVQ codes enable ICL cloning only when the matching transcript is supplied.
# No transcript is bundled, so use the WAV reference by default.
if [[ -f reference-audio.txt ]]; then
    ref_args=(--ref-spk reference-audio.spk --ref-rvq reference-audio.rvq --ref-text reference-audio.txt)
else
    ref_args=(--ref-wav reference-audio.wav)
fi

../build/qwen-tts \
    --model "$talker" \
    --codec "$codec" \
    "${ref_args[@]}" \
    --lang English \
    -o tts.wav < prompt.txt

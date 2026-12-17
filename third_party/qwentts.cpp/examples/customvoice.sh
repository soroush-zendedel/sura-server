#!/bin/bash

set -eu

script_dir="$(cd -- "$(dirname -- "$0")" && pwd)"
cd "$script_dir"

../build/qwen-tts \
    --model ../models/Qwen3-TTS-0.6B-GGUF/qwen-talker-0.6b-base-Q4_K_M.gguf \
    --codec ../models/Qwen3-TTS-0.6B-GGUF/qwen-tokenizer-12hz-Q4_K_M.gguf \
    --ref-spk reference-audio.spk \
    --lang English \
    -o customvoice.wav < prompt.txt

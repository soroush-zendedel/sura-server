# CPU examples

These scripts target the Base CPU model files at:

```text
../models/Qwen3-TTS-0.6B-GGUF/
  qwen-talker-0.6b-base-Q4_K_M.gguf
  qwen-tokenizer-12hz-Q4_K_M.gguf
```

Run the scripts from any working directory; each script changes to this
examples folder before resolving its relative model and reference paths. Build
the CPU `qwen-tts` executable first at `../build/qwen-tts`.

- `base.sh` synthesizes without a supplied reference.
- `clone.sh` uses `reference-audio.wav` and extracts voice conditioning during
  the run.
- `customvoice.sh` demonstrates cached speaker-only conditioning using
  `reference-audio.spk`. It uses the Base model; it does not select a
  CustomVoice checkpoint.
- `tts.sh` uses the WAV reference unless `reference-audio.txt` is present. If
  that transcript is provided, it uses the matching `.spk` and `.rvq` files
  for ICL cloning. The transcript is not bundled because it must match the
  recording exactly.

The WAV, `.spk`, and `.rvq` files are supplied reference assets. Keep
`reference-audio-LICENSE.md` with them and follow its terms.

"""Check first-run setup without models or native inference."""
import json
import os
from pathlib import Path
import pty
import select
import shutil
import subprocess
import tempfile
import time
import unittest

LAUNCHER = Path(__file__).resolve().parents[1] / "tools/linux-launcher.sh"


class LauncherTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.package = self.root / "package with spaces"
        (self.package / "bin").mkdir(parents=True)
        shutil.copyfile(LAUNCHER, self.package / "sura-server")
        (self.package / "sura-server").chmod(0o755)
        fake = self.package / "bin/sura-server"
        fake.write_text(
            "#!/usr/bin/env python3\nimport os,json,sys\n"
            "print(json.dumps({'args':sys.argv[1:],'env':{k:v for k,v in os.environ.items() "
            "if k.startswith('SURA_')},'cwd':os.getcwd()}))\n"
        )
        fake.chmod(0o755)
        self.models = self.root / "model files"
        self.models.mkdir()
        for name in ("qwen-talker-0.6b-base-Q4_K_M.gguf", "qwen-tokenizer-12hz-Q4_K_M.gguf"):
            (self.models / name).write_bytes(b"GGUF fixture")
        self.personas = self.root / "persona files"
        (self.personas / "default").mkdir(parents=True)
        (self.personas / "catalog.json").write_text('{"emotion_ids":["neutral"]}')
        (self.personas / "default/neutral.wav").write_bytes(b"RIFF fixture")
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("SURA_", "XDG_"))}
        self.env.update(HOME=str(self.root), SURA_MODELS_DIR=str(self.models),
                        SURA_PERSONAS_DIR=str(self.personas), SURA_SEED="42")
        self.saved = self.root / ".config/sura-server/.env"

    def run_launcher(self, *args, env=None):
        return subprocess.run([self.package / "sura-server", *args], env=env or self.env,
                              input="", capture_output=True, text=True, timeout=5)

    def test_existing_environment_needs_no_terminal_and_is_persisted(self):
        result = self.run_launcher("--no-prompt", "--port", "1130")
        self.assertEqual(result.returncode, 0, result.stderr)
        output = json.loads(result.stdout)
        self.assertEqual(output["env"]["SURA_SEED"], "42")
        self.assertEqual(output["env"]["SURA_MODELS_DIR"], str(self.models))
        self.assertEqual(output["args"][-2:], ["--port", "1130"])
        self.assertEqual(self.saved.stat().st_mode & 0o777, 0o600)
        clean = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        second = self.run_launcher(env=clean)
        self.assertEqual(second.returncode, 0, second.stderr)
        self.assertEqual(json.loads(second.stdout)["env"]["SURA_SEED"], "42")

    def test_seed_override_and_invalid_seed(self):
        self.assertEqual(self.run_launcher().returncode, 0)
        changed = dict(self.env, SURA_SEED="43")
        self.assertEqual(json.loads(self.run_launcher(env=changed).stdout)["env"]["SURA_SEED"], "43")
        result = self.run_launcher(env=dict(self.env, SURA_SEED="-2"))
        self.assertEqual(result.returncode, 2)
        self.assertIn("SURA_SEED", result.stderr)

    def test_missing_assets_fail_without_terminal(self):
        env = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        result = self.run_launcher(env=env)
        self.assertEqual(result.returncode, 2)
        self.assertIn("SURA_MODELS_DIR", result.stderr)
        self.assertFalse(self.saved.exists())

    def test_help_skips_setup(self):
        clean = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        self.assertEqual(self.run_launcher("--help", env=clean).returncode, 0)
        self.assertFalse(self.saved.exists())

    def test_openblas_bundle_defaults_to_blas_and_respects_overrides(self):
        (self.package / ".sura-server-openblas").touch()
        result = self.run_launcher()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["args"][-2:], ["--backend", "blas"])

        result = self.run_launcher("--backend", "cpu")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["args"][-4:],
                         ["--backend", "blas", "--backend", "cpu"])

        self.saved.write_text('SURA_BACKEND="cpu"\n')
        result = self.run_launcher()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("--backend", json.loads(result.stdout)["args"])

        result = self.run_launcher(env=dict(self.env, SURA_BACKEND="cpu"))
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("--backend", json.loads(result.stdout)["args"])

    def test_explicit_pair_skips_model_directory(self):
        env = dict(self.env)
        del env["SURA_MODELS_DIR"]
        env.update(SURA_TALKER=str(self.models / "qwen-talker-0.6b-base-Q4_K_M.gguf"),
                   SURA_CODEC=str(self.models / "qwen-tokenizer-12hz-Q4_K_M.gguf"))
        self.assertEqual(self.run_launcher(env=env).returncode, 0)

    def test_configuration_values_are_not_executed_as_shell_code(self):
        literal = self.root / "persona $(exit 77)"
        shutil.copytree(self.personas, literal)
        env = dict(self.env, SURA_PERSONAS_DIR=str(literal))
        self.assertEqual(self.run_launcher(env=env).returncode, 0)
        clean = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        result = self.run_launcher(env=clean)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["env"]["SURA_PERSONAS_DIR"], str(literal))

    def test_model_directory_override_supersedes_saved_explicit_pair(self):
        env = dict(self.env, SURA_TALKER=str(self.models / "qwen-talker-0.6b-base-Q4_K_M.gguf"),
                   SURA_CODEC=str(self.models / "qwen-tokenizer-12hz-Q4_K_M.gguf"))
        self.assertEqual(self.run_launcher(env=env).returncode, 0)
        result = self.run_launcher(env=self.env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("SURA_TALKER", json.loads(result.stdout)["env"])
        result = self.run_launcher("--models-dir", str(self.models), env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertNotIn("SURA_TALKER", json.loads(result.stdout)["env"])

    def test_default_data_locations_skip_all_prompts(self):
        data = self.root
        shutil.copytree(self.models, data / "models")
        shutil.copytree(self.personas, data / "personas")
        env = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        result = self.run_launcher(env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        output = json.loads(result.stdout)["env"]
        self.assertEqual(output["SURA_MODELS_DIR"], str(data / "models"))
        self.assertEqual(output["SURA_PERSONAS_DIR"], str(data / "personas"))
        self.assertEqual(output["SURA_SEED"], "-1")

    def test_xdg_config_and_cli_precedence(self):
        data = self.root / "xdg-data/sura-server"
        shutil.copytree(self.models, data / "models")
        shutil.copytree(self.personas, data / "personas")
        env = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        env.update(XDG_CONFIG_HOME=str(self.root / "xdg-config"),
                   SURA_MODELS_DIR=str(data / "models"), SURA_PERSONAS_DIR=str(data / "personas"))
        result = self.run_launcher("--seed", "43", env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)["env"]["SURA_MODELS_DIR"], str(data / "models"))
        self.assertTrue((self.root / "xdg-config/sura-server/.env").exists())
        result = self.run_launcher("--models-dir", str(data / "models"),
                                   "--personas-dir", str(data / "personas"), "--seed", "44")
        self.assertEqual(result.returncode, 0, result.stderr)
        values = json.loads(result.stdout)["env"]
        self.assertEqual(values["SURA_MODELS_DIR"], str(data / "models"))
        self.assertEqual(values["SURA_SEED"], "44")

    def test_clear_cache_preserves_assets_and_unrelated_files(self):
        self.assertEqual(self.run_launcher().returncode, 0)
        cache = self.root / ".cache/sura-server/conditioning"
        cache.mkdir(parents=True, exist_ok=True)
        for suffix in (".spk", ".rvq", ".json", ".spk.tmp-123"):
            (cache / ("a" * 64 + suffix)).write_bytes(b"cache")
        (cache / "keep.json").write_text("keep")
        (cache / ("a" * 64 + ".wav")).write_bytes(b"voice")
        result = self.run_launcher("--clear-cache")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(sorted(p.name for p in cache.iterdir()),
                         ["a" * 64 + ".wav", "keep.json"])
        self.assertTrue(self.saved.exists())
        self.assertTrue((self.personas / "default/neutral.wav").exists())
        self.assertTrue((self.models / "qwen-talker-0.6b-base-Q4_K_M.gguf").exists())

    def test_reset_config_exits_without_prompts_or_cache_deletion(self):
        self.assertEqual(self.run_launcher().returncode, 0)
        cache = self.root / ".cache/sura-server/conditioning"
        (cache / ("a" * 64 + ".spk")).write_bytes(b"cache")
        clean = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        result = self.run_launcher("--reset-config", env=clean)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(self.saved.exists())
        self.assertTrue((cache / ("a" * 64 + ".spk")).exists())
        self.assertEqual(self.run_launcher(env=clean).returncode, 2)

    def test_fresh_start_clears_saved_cache_override_and_reuses_environment(self):
        self.assertEqual(self.run_launcher().returncode, 0)
        custom = self.root / "custom-cache"
        custom.mkdir()
        (custom / ("a" * 64 + ".spk")).write_bytes(b"cache")
        with self.saved.open("a") as out:
            out.write('SURA_CACHE_DIR="' + str(custom) + '"')
        result = self.run_launcher("--fresh-start", "--setup-only")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse(list(custom.iterdir()))
        self.assertIn('SURA_SEED="42"', self.saved.read_text())
        self.assertNotIn("SURA_CACHE_DIR", self.saved.read_text())

    def test_maintenance_refuses_running_server(self):
        fake = self.package / "bin/sura-server"
        with fake.open("a") as output:
            output.write("import time; time.sleep(30)\n")
        process = subprocess.Popen([self.package / "sura-server"], env=self.env,
                                   stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,
                                   stderr=subprocess.DEVNULL)
        try:
            deadline = time.monotonic() + 5
            while not self.saved.exists():
                self.assertIsNone(process.poll())
                self.assertLess(time.monotonic(), deadline)
                time.sleep(.02)
            time.sleep(.1)
            result = self.run_launcher("--reset-config")
            self.assertEqual(result.returncode, 2, result.stderr)
            self.assertIn("Stop launcher-started servers", result.stderr)
            self.assertTrue(self.saved.exists())
        finally:
            process.terminate()
            process.wait(timeout=5)

    def test_explicit_download_works_unattended_without_real_network(self):
        helper = self.package / "tools/download-default-model.sh"
        helper.parent.mkdir()
        helper.write_text("""#!/usr/bin/env bash
set -e
mkdir -p "$2"
printf 'GGUF fixture' > "$2/qwen-talker-0.6b-base-Q4_K_M.gguf"
printf 'GGUF fixture' > "$2/qwen-tokenizer-12hz-Q4_K_M.gguf"
""")
        models = self.root / "download destination"
        env = dict(self.env, SURA_MODELS_DIR=str(models))
        result = self.run_launcher("--download-models", "--setup-only", env=env)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertTrue((models / "qwen-talker-0.6b-base-Q4_K_M.gguf").exists())
        self.assertIn("883879808 bytes", result.stderr)
        self.assertIn(str(models), self.saved.read_text())

    def test_interactive_download_requires_the_download_answer(self):
        helper = self.package / "tools/download-default-model.sh"
        helper.parent.mkdir()
        helper.write_text("""#!/usr/bin/env bash
set -e
mkdir -p "$2"
printf 'GGUF fixture' > "$2/qwen-talker-0.6b-base-Q4_K_M.gguf"
printf 'GGUF fixture' > "$2/qwen-tokenizer-12hz-Q4_K_M.gguf"
""")
        models = self.root / "downloaded"
        env = dict(self.env, SURA_MODELS_DIR=str(models))
        master, slave = pty.openpty()
        process = subprocess.Popen([self.package / "sura-server", "--setup-only"], env=env,
                                   stdin=slave, stdout=slave, stderr=slave)
        os.close(slave)
        try:
            data = bytearray()
            deadline = time.monotonic() + 5
            while b"Type download" not in data:
                self.assertLess(time.monotonic(), deadline)
                if select.select([master], [], [], .1)[0]:
                    data.extend(os.read(master, 4096))
            self.assertFalse(models.exists())
            os.write(master, b"download\n")
            self.assertEqual(process.wait(timeout=5), 0)
            self.assertTrue((models / "qwen-talker-0.6b-base-Q4_K_M.gguf").exists())
        finally:
            os.close(master)
            if process.poll() is None:
                process.kill()
                process.wait()

    def test_interactive_first_run_prompts_only_missing_settings(self):
        env = {k: v for k, v in self.env.items() if not k.startswith("SURA_")}
        master, slave = pty.openpty()
        process = subprocess.Popen([self.package / "sura-server", "--setup-only", "--seed", "42"], env=env,
                                   stdin=slave, stdout=slave, stderr=slave)
        os.close(slave)
        try:
            expected = [(b"SURA_MODELS_DIR", str(self.models)),
                        (b"SURA_PERSONAS_DIR", str(self.personas))]
            data = bytearray()
            for prompt, answer in expected:
                deadline = time.monotonic() + 5
                while prompt not in data:
                    self.assertLess(time.monotonic(), deadline)
                    if select.select([master], [], [], .1)[0]:
                        data.extend(os.read(master, 4096))
                os.write(master, (answer + "\n").encode())
                data.clear()
            self.assertEqual(process.wait(timeout=5), 0)
            self.assertIn('SURA_SEED="42"', self.saved.read_text())
        finally:
            os.close(master)
            if process.poll() is None:
                process.kill()
                process.wait()


if __name__ == "__main__":
    unittest.main()

"""Exercise user installation, upgrades and command lookup in an isolated HOME."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

INSTALLER = Path(__file__).resolve().parents[1] / "tools/install-linux.sh"
LAUNCHER = Path(__file__).resolve().parents[1] / "tools/linux-launcher.sh"
UNINSTALLER = Path(__file__).resolve().parents[1] / "tools/uninstall-linux.sh"


class InstallTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.build = self.root / "build with spaces"
        self.build.mkdir()
        self.native = self.build / "sura-server"
        self.native.write_text("""#!/usr/bin/env bash
printf 'native fixture\n'
""")
        self.native.chmod(0o755)
        self.prefix = self.root / ".local"
        self.env = dict(os.environ, HOME=str(self.root),
                        PATH=str(self.prefix / "bin") + ":" + os.environ["PATH"],
                        XDG_CONFIG_HOME=str(self.root / ".config"),
                        XDG_CACHE_HOME=str(self.root / ".cache"))

    def install(self):
        return subprocess.run([INSTALLER, "--build-dir", self.build], env=self.env,
                              capture_output=True, text=True, timeout=10)

    def test_install_and_upgrade_preserve_user_data(self):
        (self.root / "models").mkdir()
        (self.root / "models/keep.gguf").write_bytes(b"keep")
        first = self.install()
        self.assertEqual(first.returncode, 0, first.stderr)
        command = self.prefix / "bin/sura-server"
        self.assertTrue(command.is_symlink())
        self.assertTrue((self.root / "personas/default/LICENSE.md").exists())
        self.assertTrue((self.root / "personas/default/neutral.wav").read_bytes().startswith(b"RIFF"))
        self.assertTrue((self.prefix / "lib/sura-server/bin/sura-server").exists())
        result = subprocess.run(["sura-server", "--help"], env=self.env,
                                capture_output=True, text=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("native fixture", result.stdout)
        self.assertEqual(self.install().returncode, 0)
        self.assertEqual((self.root / "models/keep.gguf").read_bytes(), b"keep")

    def test_missing_path_is_added_idempotently_to_bash_startup(self):
        self.env["PATH"] = os.environ["PATH"]
        self.env["SHELL"] = "/bin/bash"
        self.assertEqual(self.install().returncode, 0)
        self.assertEqual(self.install().returncode, 0)
        for name in (".profile", ".bashrc"):
            text = (self.root / name).read_text()
            self.assertEqual(text.count("# sura-server user PATH"), 1)
            self.assertIn('export PATH="$HOME/.local/bin:$PATH"', text)

    def test_bundled_persona_is_installed_offline_without_overwriting(self):
        personas = self.root / "personas"
        (personas / "default").mkdir(parents=True)
        (personas / "default/neutral.wav").write_bytes(b"existing personal recording")
        self.assertEqual(self.install().returncode, 0)
        self.assertEqual((personas / "default/neutral.wav").read_bytes(),
                         b"existing personal recording")
        self.assertTrue((personas / "catalog.json").exists())
        self.assertFalse((personas / "default/LICENSE.md").exists())
        self.assertTrue((self.prefix / "lib/sura-server/tools/download-default-model.sh").exists())

    def test_unrelated_command_is_not_overwritten(self):
        command = self.prefix / "bin/sura-server"
        command.parent.mkdir(parents=True)
        command.write_text("unrelated")
        result = self.install()
        self.assertEqual(result.returncode, 2)
        self.assertEqual(command.read_text(), "unrelated")

    def test_release_bundle_installs_offline_and_runs_from_package_libraries(self):
        package = self.root / "sura-server-linux-x86_64-test"
        (package / "bin").mkdir(parents=True)
        (package / "tools").mkdir()
        (package / "licenses").mkdir()
        (package / "personas/default").mkdir(parents=True)
        (package / "lib").mkdir()
        (package / ".sura-server-bundle").touch()
        (package / "bin/sura-server").write_text(self.native.read_text())
        (package / "bin/sura-server").chmod(0o755)
        (package / "sura-server").write_bytes(LAUNCHER.read_bytes())
        (package / "sura-server").chmod(0o755)
        (package / "install.sh").write_bytes(INSTALLER.read_bytes())
        (package / "install.sh").chmod(0o755)
        (package / "tools/download-default-model.sh").write_text("#!/bin/sh\nexit 0\n")
        (package / "tools/download-default-model.sh").chmod(0o755)
        (package / "tools/uninstall-linux.sh").write_bytes(UNINSTALLER.read_bytes())
        (package / "personas/catalog.json").write_text('{"personas":[]}\n')
        (package / "personas/default/neutral.wav").write_bytes(b"RIFF bundle")
        (package / "personas/default/neutral.txt").write_text("Default transcript\n")
        (package / "personas/default/LICENSE.md").write_text("Voice terms\n")
        (package / "licenses/LICENSE").write_text("Apache\n")
        (package / "licenses/runtime-copyright").write_text("Runtime notice\n")

        result = subprocess.run([package / "install.sh", "--prefix", self.prefix,
                                 "--no-path-update"], env=self.env,
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        installed = self.prefix / "lib/sura-server"
        self.assertIn("native fixture", subprocess.run(
            [self.prefix / "bin/sura-server", "--help"], env=self.env,
            capture_output=True, text=True, timeout=5).stdout)
        self.assertEqual((installed / "licenses/runtime-copyright").read_text(),
                         "Runtime notice\n")
        self.assertTrue((installed / "tools/uninstall-linux.sh").is_file())
        self.assertEqual((self.root / "personas/default/neutral.txt").read_text(),
                         "Default transcript\n")

    def test_uninstall_removes_program_setup_cache_and_path_block_but_keeps_assets(self):
        self.assertEqual(self.install().returncode, 0)
        path_block = '# sura-server user PATH\ncase ":$PATH:" in\n  *":$HOME/.local/bin:"*) ;;\n  *) export PATH="$HOME/.local/bin:$PATH" ;;\nesac\n'
        (self.root / ".profile").write_text(path_block)
        (self.root / ".bashrc").write_text(path_block)
        (self.root / "models").mkdir()
        (self.root / "personas/default").mkdir(parents=True, exist_ok=True)
        (self.root / "models/keep.gguf").write_bytes(b"model")
        (self.root / "personas/default/neutral.wav").write_bytes(b"voice")
        config_dir = self.root / ".config/sura-server"
        cache_dir = self.root / ".cache/sura-server"
        config_dir.mkdir(parents=True)
        cache_dir.mkdir(parents=True)
        (config_dir / ".env").write_text("SURA_SEED=42\n")
        (cache_dir / "cache-entry").write_text("cache")
        result = subprocess.run(["sura-server", "--uninstall"], env=self.env,
                                capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((self.prefix / "bin/sura-server").exists())
        self.assertFalse((self.prefix / "lib/sura-server").exists())
        self.assertFalse(config_dir.exists())
        self.assertFalse(cache_dir.exists())
        self.assertEqual((self.root / "models/keep.gguf").read_bytes(), b"model")
        self.assertEqual((self.root / "personas/default/neutral.wav").read_bytes(), b"voice")
        self.assertNotIn("# sura-server user PATH", (self.root / ".profile").read_text())
        self.assertNotIn("# sura-server user PATH", (self.root / ".bashrc").read_text())

    def test_optional_data_removal_requires_yes_when_unattended(self):
        self.assertEqual(self.install().returncode, 0)
        model_dir = self.root / "shared-models"
        persona_dir = self.root / "shared-personas"
        model_dir.mkdir()
        persona_dir.mkdir()
        (model_dir / "weights.gguf").write_bytes(b"model")
        (persona_dir / "private.wav").write_bytes(b"voice")
        env = dict(self.env, SURA_MODELS_DIR=str(model_dir),
                   SURA_PERSONAS_DIR=str(persona_dir))
        denied = subprocess.run(["sura-server", "--uninstall", "--remove-models"],
                                env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(denied.returncode, 2)
        self.assertTrue(model_dir.exists())
        self.assertTrue((self.prefix / "lib/sura-server").exists())
        removed = subprocess.run(
            ["sura-server", "--uninstall", "--remove-models", "--remove-personas", "--yes"],
            env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(removed.returncode, 0, removed.stderr)
        self.assertFalse(model_dir.exists())
        self.assertFalse(persona_dir.exists())

    def test_uninstall_refuses_to_remove_home_as_model_directory(self):
        self.assertEqual(self.install().returncode, 0)
        env = dict(self.env, SURA_MODELS_DIR=str(self.root))
        result = subprocess.run(
            ["sura-server", "--uninstall", "--remove-models", "--yes"],
            env=env, capture_output=True, text=True, timeout=10)
        self.assertEqual(result.returncode, 2)
        self.assertTrue((self.prefix / "lib/sura-server").exists())


if __name__ == "__main__":
    unittest.main()

"""Exercise user installation, upgrades and command lookup in an isolated HOME."""
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

INSTALLER = Path(__file__).resolve().parents[1] / "tools/install-linux.sh"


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
                        PATH=str(self.prefix / "bin") + ":" + os.environ["PATH"])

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


if __name__ == "__main__":
    unittest.main()

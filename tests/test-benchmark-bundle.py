"""Portable benchmark exports must retain links and reject altered artifacts."""
import hashlib
import importlib.util
import json
from pathlib import Path
import tempfile
import shutil
import subprocess
import sys
import unittest
import zipfile

spec = importlib.util.spec_from_file_location(
    "benchmark_bundle", Path(__file__).resolve().parents[1] / "tools/benchmark-bundle.py"
)
bundle = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bundle)


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / "example"
        (self.root / "audio").mkdir(parents=True)
        self.audio = self.root / "audio/sample.wav"
        self.audio.write_bytes(b"synthetic fixture")
        self.manifest = {"artifacts": [{
            "path": "audio/sample.wav", "bytes": self.audio.stat().st_size,
            "sha256": hashlib.sha256(self.audio.read_bytes()).hexdigest(),
        }]}
        self.write_manifest()
        (self.root / "report.md").write_text("[sample](audio/sample.wav)")
        self.archive = Path(self.temp.name) / "example.zip"

    def write_manifest(self):
        (self.root / "manifest.json").write_text(json.dumps(self.manifest))

    def test_export_preserves_portable_structure(self):
        self.assertEqual(bundle.export(self.root, self.archive), 3)
        with zipfile.ZipFile(self.archive) as archive:
            self.assertIn("example/audio/sample.wav", archive.namelist())
            self.assertIn("example/report.md", archive.namelist())
        self.assertTrue(self.archive.with_suffix(".zip.sha256").exists())
        with self.assertRaises(FileExistsError):
            bundle.export(self.root, self.archive)

    def test_missing_and_changed_recordings_are_rejected(self):
        self.audio.write_bytes(b"changed")
        with self.assertRaises(ValueError):
            bundle.export(self.root, self.archive)
        self.audio.unlink()
        with self.assertRaises(FileNotFoundError):
            bundle.export(self.root, self.archive)

    def test_broken_report_link_is_rejected(self):
        (self.root / "report.md").write_text("[missing](audio/missing.wav)")
        with self.assertRaises(ValueError):
            bundle.export(self.root, self.archive)
        self.assertFalse(self.archive.exists())

    def test_path_escape_is_rejected(self):
        self.manifest["artifacts"][0]["path"] = "../outside.wav"
        self.write_manifest()
        with self.assertRaises(ValueError):
            bundle.export(self.root, self.archive)

    def test_source_links_cannot_hide_ignored_audio(self):
        checkout = Path(self.temp.name) / "checkout"
        (checkout / "tools").mkdir(parents=True)
        (checkout / "private").mkdir()
        (checkout / "private/sample.wav").write_bytes(b"fixture")
        (checkout / ".gitignore").write_text("/private/")
        (checkout / "README.md").write_text("[sample](private/sample.wav)")
        checker = Path(__file__).resolve().parents[1] / "tools/check-doc-links.py"
        shutil.copyfile(checker, checkout / "tools/check-doc-links.py")
        subprocess.run(["git", "init", "-q", str(checkout)], check=True)
        result = subprocess.run([sys.executable, str(checkout / "tools/check-doc-links.py")],
                                capture_output=True, text=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("excluded from source", result.stderr)

    def test_symlink_is_rejected(self):
        self.audio.unlink()
        self.audio.symlink_to(self.root / "report.md")
        with self.assertRaises(ValueError):
            bundle.export(self.root, self.archive)


if __name__ == "__main__":
    unittest.main()

"""Source archives must include distribution terms and exclude local assets."""
import importlib.util
import io
from pathlib import Path
import tarfile
import tempfile
import unittest

spec = importlib.util.spec_from_file_location(
    "source_archive", Path(__file__).resolve().parents[1] / "tools/source-archive.py"
)
tool = importlib.util.module_from_spec(spec)
spec.loader.exec_module(tool)

REQUIRED = ["README.md", "LICENSE", "NOTICE", "CMakeLists.txt",
            "personas/default/neutral.wav", "personas/default/LICENSE.md",
            "third_party/qwentts.cpp/LICENSE", "third_party/qwentts.cpp/ggml/LICENSE"]


class ArchiveTests(unittest.TestCase):
    def make_archive(self, names):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        archive = Path(temp.name) / "source.tar.gz"
        with tarfile.open(archive, "w:gz") as output:
            for name in names:
                data = b"fixture"
                member = tarfile.TarInfo("sura-server/" + name)
                member.size = len(data)
                output.addfile(member, io.BytesIO(data))
        return archive

    def test_required_distribution_files(self):
        self.assertEqual(tool.verify(self.make_archive(REQUIRED)), len(REQUIRED))
        with self.assertRaises(ValueError):
            tool.verify(self.make_archive(["README.md"]))

    def test_symlink_is_rejected(self):
        archive = self.make_archive(REQUIRED)
        with tarfile.open(archive, "w:gz") as output:
            member = tarfile.TarInfo("sura-server/models")
            member.type = tarfile.SYMTYPE
            member.linkname = "/outside/models"
            output.addfile(member)
        with self.assertRaises(ValueError):
            tool.verify(archive)

    def test_local_and_generated_assets_are_rejected(self):
        for name in [".env", ".aws/credentials", "models/model.gguf",
                     "personas/private/voice.wav", "outputs/audio.wav",
                     "demo/output/audio.wav", "demo/media/unreviewed.wav",
                     "sura-server-rust/Cargo.toml", "../outside", "build/server.o"]:
            with self.subTest(name=name), self.assertRaises(ValueError):
                tool.verify(self.make_archive(REQUIRED + [name]))

    def test_reviewed_generated_demo_audio_is_allowed(self):
        demo_audio = "demo/media/bus-stop-conversation.wav"
        self.assertEqual(
            tool.verify(self.make_archive(REQUIRED + [demo_audio])), len(REQUIRED) + 1
        )


if __name__ == "__main__":
    unittest.main()

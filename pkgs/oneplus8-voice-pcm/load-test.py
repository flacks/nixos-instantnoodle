"""Check the kernel, boot, module and call gates before a leaf module load."""

import hashlib
import importlib.util
import os
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location(
    "pcm_load", Path(__file__).with_name("load.py")
)
loader = importlib.util.module_from_spec(spec)
spec.loader.exec_module(loader)


class LoadTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(
            dir=os.environ.get("TMPDIR", "/dev/shm")
        )
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        self.write("proc/sys/kernel/random/boot_id", "boot-a\n")
        self.write(
            "proc/device-tree/compatible", "oneplus,instantnoodle\0qcom,sm8250\0"
        )
        self.write("run/booted-system/kernel", "")
        kernel = str((self.root / "run/booted-system/kernel").resolve().parent)
        self.note = hashlib.sha256(b"identity").hexdigest()
        self.write("sys/module/q6voice/notes/.note.gnu.build-id", "identity")
        self.write("sys/module/q6voice_pcm/notes/.note.gnu.build-id", "identity")
        self.write("sys/module/q6voice_common/notes/.note.gnu.build-id", "identity")
        self.write("endpoint.ko", "identity")
        self.write("topology.ko", "identity")
        self.manifest = {
            "kernel": kernel,
            "module": str(self.root / "endpoint.ko"),
            "sha256": self.note,
            "note_sha256": self.note,
            "core": {"q6voice_pcm": self.note, "q6voice_common": self.note},
            "topology": {
                "module": str(self.root / "topology.ko"),
                "sha256": self.note,
                "note_sha256": self.note,
            },
        }
        self.qualification = {
            "boot": "boot-a",
            "kernel": kernel,
            "modules": {"q6voice": self.note},
        }
        self.calls = "ao 0"
        self.commands = []

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def command(self, argv):
        self.commands.append(argv)
        if argv[0] == "busctl":
            return self.calls
        if argv == ["insmod", self.manifest["module"], "arm=1"]:
            self.write(
                "sys/module/oneplus8_voice_pcm/notes/.note.gnu.build-id", "identity"
            )
            self.write("sys/module/oneplus8_voice_pcm/parameters/arm", "Y\n")
            self.write("proc/asound/card1/id", "Q6Voice\n")
        else:
            self.assertEqual(
                argv, ["insmod", self.manifest["topology"]["module"], "arm=1"]
            )
            self.write(
                "sys/module/oneplus8_voice_pcm_topology/notes/.note.gnu.build-id",
                "identity",
            )
            for name in ("arm", "registered"):
                self.write(
                    "sys/module/oneplus8_voice_pcm_topology/parameters/" + name, "Y\n"
                )
        return ""

    def load(self):
        loader.load(self.manifest, self.qualification, self.root, self.command)

    def assert_no_load(self):
        with self.assertRaises((RuntimeError, FileNotFoundError)):
            self.load()
        self.assertFalse(any(c[0] == "insmod" for c in self.commands))

    def test_load_once(self):
        self.load()
        self.load()
        self.assertEqual(sum(c[0] == "insmod" for c in self.commands), 2)

    def test_changed_boot(self):
        self.qualification["boot"] = "boot-b"
        self.assert_no_load()

    def test_changed_kernel(self):
        self.manifest["kernel"] = "/different/kernel"
        self.assert_no_load()

    def test_changed_core(self):
        self.write("sys/module/q6voice_pcm/notes/.note.gnu.build-id", "different")
        self.assert_no_load()

    def test_changed_common_transport(self):
        self.write("sys/module/q6voice_common/notes/.note.gnu.build-id", "different")
        self.assert_no_load()

    def test_changed_endpoint(self):
        self.write("endpoint.ko", "different")
        self.assert_no_load()

    def test_active_call(self):
        self.calls = 'ao 1 "/call/1"'
        self.assert_no_load()

    def test_changed_topology_file(self):
        self.write("topology.ko", "different")
        self.assert_no_load()

    def test_never_replace_loaded_topology(self):
        self.load()
        self.commands.clear()
        self.write(
            "sys/module/oneplus8_voice_pcm_topology/notes/.note.gnu.build-id",
            "different",
        )
        self.assert_no_load()

    def test_registration_not_acknowledged(self):
        self.load()
        self.commands.clear()
        self.write(
            "sys/module/oneplus8_voice_pcm_topology/parameters/registered", "N\n"
        )
        self.assert_no_load()

    def test_never_replace_loaded_endpoint(self):
        self.load()
        self.commands.clear()
        self.write(
            "sys/module/oneplus8_voice_pcm/notes/.note.gnu.build-id", "different"
        )
        self.assert_no_load()

    def test_other_device(self):
        self.write("proc/device-tree/compatible", "oneplus,kebab\0")
        self.assert_no_load()


if __name__ == "__main__":
    unittest.main()

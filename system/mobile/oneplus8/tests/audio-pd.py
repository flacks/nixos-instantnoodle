"""Exercise firmware publication and AudioPD prerequisites without private blobs."""

import hashlib
import importlib.util
import os
from pathlib import Path
import struct
import tempfile
import unittest
from unittest.mock import patch


spec = importlib.util.spec_from_file_location(
    "audio_pd", Path(__file__).resolve().parents[1] / "audio-pd.py"
)
audio = importlib.util.module_from_spec(spec)
spec.loader.exec_module(audio)


class AudioPD(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR", "/dev/shm"))
        self.addCleanup(scratch.cleanup)
        self.base = Path(scratch.name)
        self.source = self.base / "source"
        self.source.mkdir(mode=0o700)
        for name in audio.DIRECTORIES:
            (self.source / name).mkdir(mode=0o700)
        fixtures = {name: ("Synthetic " + name).encode() for name in audio.FILES}
        for name, data in fixtures.items():
            (self.source / name).write_bytes(data)
            (self.source / name).chmod(0o400)
        context = patch.object(
            audio,
            "FILES",
            {name: hashlib.sha256(data).hexdigest() for name, data in fixtures.items()},
        )
        context.start()
        self.addCleanup(context.stop)
        self.state = self.base / "state"

    def test_provision_and_verify(self):
        # Only the allowlist is provisioned, even from a larger preserved tree.
        (self.source / "unrelated").write_text("not served")
        audio.provision(self.source, self.state)
        audio.check_state(self.state)
        self.assertEqual(len(list((self.state / "root").rglob("*.so.1"))), 3)
        self.assertFalse((self.state / "root/unrelated").exists())
        with self.assertRaises(FileExistsError):
            audio.provision(self.source, self.state)
        audio.check_state(self.state)

    def test_interrupted_copy_does_not_publish(self):
        with patch.object(
            audio.os, "fsync", side_effect=OSError("injected I/O failure")
        ):
            with self.assertRaises(OSError):
                audio.provision(self.source, self.state)
        self.assertFalse(self.state.exists())
        self.assertFalse(self.state.with_suffix(".provisioning").exists())
        audio.provision(self.source, self.state)

    def test_foreign_staging_directory_is_preserved(self):
        staging = self.state.with_suffix(".provisioning")
        staging.mkdir()
        (staging / "owned-by-another-operation").touch()
        with self.assertRaises(FileExistsError):
            audio.provision(self.source, self.state)
        self.assertTrue((staging / "owned-by-another-operation").exists())

    def test_modified_or_writable_file_is_rejected(self):
        file = self.source / next(iter(audio.FILES))
        file.chmod(0o600)
        with self.assertRaises(ValueError):
            audio.provision(self.source, self.state)
        file.write_text("wrong firmware")
        file.chmod(0o400)
        with self.assertRaises(ValueError):
            audio.provision(self.source, self.state)
        self.assertFalse(self.state.exists())

    def test_file_and_directory_links_are_rejected(self):
        file = self.source / next(iter(audio.FILES))
        original = file.with_suffix(".saved")
        file.rename(original)
        file.symlink_to(original)
        with self.assertRaises(OSError):
            audio.read_firmware(self.source)
        file.unlink()
        original.rename(file)
        directory = self.source / "acdb"
        directory.rename(self.source / "saved")
        directory.symlink_to(self.source / "saved", target_is_directory=True)
        with self.assertRaises(ValueError):
            audio.read_firmware(self.source)

    def test_unsafe_state_or_extra_files_are_rejected(self):
        audio.provision(self.source, self.state)
        self.state.chmod(0o755)
        with self.assertRaises(ValueError):
            audio.check_state(self.state)
        self.state.chmod(0o700)
        extra = self.state / "root/extra"
        extra.symlink_to(self.base)
        with self.assertRaises(ValueError):
            audio.check_state(self.state)

    def test_state_symlink_is_preserved(self):
        self.state.symlink_to(self.base / "missing")
        with self.assertRaises(FileExistsError):
            audio.provision(self.source, self.state)
        self.assertTrue(self.state.is_symlink())

    def test_platform_discovery_and_prerequisites(self):
        sysfs = self.base / "sys"
        dt = sysfs / "firmware/devicetree/base"
        heap = dt / "reserved-memory/adsp-rpc-remote-heap"
        domain = sysfs / "bus/rpmsg/devices/adsp-fastrpc/of_node"
        processor = sysfs / "class/remoteproc/remoteproc99"
        for directory in (heap, domain, processor):
            directory.mkdir(parents=True)
        (dt / "compatible").write_bytes(b"oneplus,instantnoodle\0qcom,sm8250\0")
        (domain / "label").write_bytes(b"adsp\0")
        (processor / "name").write_text("adsp\n")
        (processor / "state").write_text("running\n")
        for path, cells in {
            heap / "size": (0, 0x800000),
            heap / "alignment": (0, 0x400000),
            heap / "phandle": (123,),
            domain / "memory-region": (123,),
            domain / "qcom,vmids": (22, 37),
        }.items():
            path.write_bytes(struct.pack(">" + "I" * len(cells), *cells))
        audio.check_platform(sysfs, Path("/dev/null"))
        for path, bad in {
            dt / "compatible": b"oneplus,kebab\0qcom,sm8250\0",
            domain / "qcom,vmids": struct.pack(">I", 22),
            domain / "memory-region": struct.pack(">I", 456),
            processor / "state": b"offline\n",
        }.items():
            with self.subTest(path=path):
                original = path.read_bytes()
                path.write_bytes(bad)
                with self.assertRaises(ValueError):
                    audio.check_platform(sysfs, Path("/dev/null"))
                path.write_bytes(original)


if __name__ == "__main__":
    unittest.main()

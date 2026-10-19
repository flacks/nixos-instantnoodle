import hashlib
import os
import tempfile
import unittest
from pathlib import Path

from prepare import prepare


class FirmwareSetup(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory()
        self.addCleanup(self.scratch.cleanup)
        self.root = Path(self.scratch.name) / "state"
        self.destination = Path(self.scratch.name) / "firmware"
        self.destination.mkdir()
        self.root.mkdir(mode=0o700)
        (self.root / "firmware").mkdir(mode=0o700)
        parent = self.root
        for name in ("state", "mnt", "vendor", "persist", "data"):
            parent /= name
            parent.mkdir(mode=0o700)
        for name, size in (
            ("gf_persist_unlock.so", 296976),
            ("gf_preprocess_unlock.so", 68),
        ):
            self.write(parent / name, bytes(size))
        self.manifest = {}
        for name, contents in (
            ("gfp9608.mdt", b"signed header"),
            ("gfp9608.b00", b"segment"),
        ):
            self.write(self.root / "firmware" / name, contents)
            self.manifest[name] = {
                "size": len(contents),
                "sha256": hashlib.sha256(contents).hexdigest(),
            }

    def write(self, path, contents):
        path.write_bytes(contents)
        path.chmod(0o600)

    def run_setup(self):
        prepare(self.root, self.destination, self.manifest)

    def test_complete_setup_and_repeat(self):
        self.run_setup()
        self.run_setup()
        for name in self.manifest:
            self.assertEqual(
                os.readlink(self.destination / name), str(self.root / "firmware" / name)
            )

    def test_bad_digest_publishes_nothing(self):
        self.write(self.root / "firmware/gfp9608.b00", b"changed")
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            self.run_setup()
        self.assertEqual(list(self.destination.iterdir()), [])

    def test_conflicting_destination_is_preserved(self):
        target = self.destination / "gfp9608.b00"
        target.symlink_to("/missing/other-provider")
        with self.assertRaisesRegex(ValueError, "already owned"):
            self.run_setup()
        self.assertEqual(os.readlink(target), "/missing/other-provider")
        self.assertFalse((self.destination / "gfp9608.mdt").exists())

    def test_shared_calibration_directory_is_rejected(self):
        (self.root / "state/mnt/vendor").chmod(0o755)
        with self.assertRaisesRegex(ValueError, "private directory"):
            self.run_setup()
        self.assertEqual(list(self.destination.iterdir()), [])

    def test_calibration_symlink_is_rejected(self):
        target = self.root / "state/mnt/vendor/persist/data/gf_preprocess_unlock.so"
        saved = target.with_suffix(".saved")
        target.rename(saved)
        target.symlink_to(saved)
        with self.assertRaisesRegex(ValueError, "Invalid private file"):
            self.run_setup()
        self.assertEqual(list(self.destination.iterdir()), [])

    def test_earlier_firmware_search_path_is_checked(self):
        earlier = Path(self.scratch.name) / "earlier"
        earlier.mkdir()
        self.write(earlier / "gfp9608.b00", b"changed")
        with self.assertRaisesRegex(ValueError, "earlier search path"):
            prepare(self.root, self.destination, self.manifest, [earlier])
        self.assertEqual(list(self.destination.iterdir()), [])


if __name__ == "__main__":
    unittest.main()

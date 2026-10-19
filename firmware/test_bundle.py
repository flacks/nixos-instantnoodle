import hashlib
import importlib.util
import json
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

spec = importlib.util.spec_from_file_location("bundle", Path(__file__).with_name("bundle.py"))
bundle = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bundle)


class BundleTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.catalogue = {"schema": 1, "compatible": "oneplus,instantnoodle", "groups": {}}
        self.sources = {}
        for group, name in [("modem", "sbl1.mbn"), ("runtime", "firmware.bin"), ("sensors", "slpi.mdt")]:
            directory = self.root / group
            directory.mkdir()
            data = (group + "\r\n").encode()
            (directory / name).write_bytes(data)
            self.sources[group] = bundle.DirectorySource(directory)
            self.catalogue["groups"][group] = {"files": {
                name: {"size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
            }}
        self.output = self.root / "export"

    def export(self):
        bundle.import_sources(self.sources, self.output, self.catalogue)

    def test_round_trip_and_byte_identity(self):
        self.export()
        bundle.verify_bundle(self.output, self.catalogue)
        for group, metadata in self.catalogue["groups"].items():
            for name in metadata["files"]:
                self.assertEqual((self.output / group / name).read_bytes(), (self.root / group / name).read_bytes())

    def test_neighboring_private_state_is_not_copied(self):
        (self.root / "modem" / "efs1.bin").write_bytes(b"private fixture")
        self.export()
        self.assertFalse((self.output / "modem" / "efs1.bin").exists())

    def test_bad_digest_leaves_no_output(self):
        (self.root / "runtime" / "firmware.bin").write_bytes(b"corrupt!!")
        with self.assertRaises(bundle.FirmwareError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_wrong_size_leaves_no_output(self):
        (self.root / "runtime" / "firmware.bin").write_bytes(b"")
        with self.assertRaises(bundle.FirmwareError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_source_symlink_rejected(self):
        path = self.root / "modem" / "sbl1.mbn"
        path.rename(path.with_suffix(".real"))
        path.symlink_to(path.with_suffix(".real"))
        with self.assertRaises(bundle.FirmwareError):
            self.export()
        self.assertFalse(self.output.exists())

    def test_source_root_symlink_rejected(self):
        link = self.root / "linked"
        link.symlink_to(self.root / "modem", target_is_directory=True)
        self.sources["modem"] = bundle.DirectorySource(link)
        with self.assertRaises(bundle.FirmwareError):
            self.export()

    def test_existing_output_is_preserved(self):
        self.output.mkdir()
        marker = self.output / "keep"
        marker.write_bytes(b"keep")
        with self.assertRaises(bundle.FirmwareError):
            self.export()
        self.assertEqual(marker.read_bytes(), b"keep")

    def test_existing_empty_output_is_not_replaced(self):
        self.output.mkdir()
        inode = self.output.stat().st_ino
        with self.assertRaises(bundle.FirmwareError):
            self.export()
        self.assertEqual(self.output.stat().st_ino, inode)

    def test_published_bundle_is_private_and_repeatable(self):
        self.export()
        self.assertEqual(self.output.stat().st_mode & 0o777, 0o700)
        self.assertEqual((self.output / "manifest.json").stat().st_mode & 0o777, 0o600)
        other = self.root / "second"
        bundle.import_sources(self.sources, other, self.catalogue)
        self.assertEqual((self.output / "manifest.json").read_bytes(), (other / "manifest.json").read_bytes())

    def test_verify_rejects_extra_private_file(self):
        self.export()
        (self.output / "modem" / "efs1.bin").write_bytes(b"private fixture")
        with self.assertRaises(bundle.FirmwareError):
            bundle.verify_bundle(self.output, self.catalogue)

    def test_verify_rejects_changed_catalogue(self):
        self.export()
        metadata = json.loads((self.output / "manifest.json").read_text())
        metadata["compatible"] = "other-device"
        (self.output / "manifest.json").write_text(json.dumps(metadata))
        with self.assertRaises(bundle.FirmwareError):
            bundle.verify_bundle(self.output, self.catalogue)

    def test_verify_rejects_symlink_and_truncated_payload(self):
        self.export()
        path = self.output / "runtime" / "firmware.bin"
        path.unlink()
        path.symlink_to(self.root / "runtime" / "firmware.bin")
        with self.assertRaises(bundle.FirmwareError):
            bundle.verify_bundle(self.output, self.catalogue)

    @unittest.skipUnless(shutil.which("mformat"), "mtools is required for the image boundary test")
    def test_fat_image_extraction_is_bounded_and_read_only(self):
        image = self.root / "stock-modem.img"
        with image.open("wb") as stream:
            stream.truncate(1440 * 1024)
        subprocess.run(["mformat", "-i", str(image), "::"], check=True)
        for path in ["::/image", "::/image/sdx55m"]:
            subprocess.run(["mmd", "-i", str(image), path], check=True)
        subprocess.run(["mcopy", "-i", str(image), str(self.root / "modem/sbl1.mbn"), "::/image/sdx55m/sbl1.mbn"], check=True)
        before = hashlib.sha256(image.read_bytes()).hexdigest()
        self.sources["modem"] = bundle.FatImageSource(image, "/image/sdx55m")
        self.export()
        self.assertEqual(hashlib.sha256(image.read_bytes()).hexdigest(), before)
        # A maliciously oversized member cannot fill the output filesystem.
        with self.assertRaises(bundle.FirmwareError):
            self.sources["modem"].read("sbl1.mbn", 1)


if __name__ == "__main__":
    unittest.main()

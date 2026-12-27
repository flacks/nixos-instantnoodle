"""Exercise the offline rehearsal using synthetic byte strings only."""

import hashlib
import json
import os
import stat
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

TOOL = Path(__file__).with_name("calibration.py")
PERSIST = "gf_persist_unlock.so"
PREPROCESS = "gf_preprocess_unlock.so"
PAIR = {PERSIST: b"a" * 296976, PREPROCESS: b"b" * 68}


class CalibrationRehearsal(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name)
        self.output = self.root / "rehearsal"
        self.manifest = self.root / "private.json"
        self.sources = [self.root / "one.bin", self.root / "two.bin"]
        self.records = {
            name: {"size": len(blob), "sha256": hashlib.sha256(blob).hexdigest()}
            for name, blob in PAIR.items()
        }
        self.trust = {"format": 1, "owner": "test-phone", "files": self.records}
        self.write(self.manifest, json.dumps(self.trust).encode())
        for path, blob in zip(self.sources, PAIR.values()):
            self.write(path, blob)

    def write(self, path, data):
        path.write_bytes(data)
        path.chmod(0o600)

    def invoke(self, output=None, host="test-phone"):
        command = [
            sys.executable,
            "-IB",
            TOOL,
            "--check-for",
            host,
            "--manifest",
            self.manifest,
            *self.sources,
        ]
        if output is not None:
            command.extend(["--output", output])
        result = subprocess.run(
            command, cwd=self.root, capture_output=True, text=True, timeout=5
        )
        self.assertNotIn("Traceback", result.stderr)
        self.assertNotIn(str(self.root), result.stdout + result.stderr)
        return result

    def refused(self, **kwargs):
        result = self.invoke(self.output, **kwargs)
        self.assertEqual(result.returncode, 1, result.stderr)
        self.assertFalse(self.output.exists())

    def test_check_only_then_rehearse(self):
        before = set(self.root.iterdir())
        result = self.invoke()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(set(self.root.iterdir()), before)
        result = self.invoke(self.output)
        self.assertEqual(result.returncode, 0, result.stderr)
        path = self.output
        for component in ("state", "mnt", "vendor", "persist", "data"):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o700)
            self.assertEqual([item.name for item in path.iterdir()], [component])
            path /= component
        self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o700)
        self.assertEqual({item.name for item in path.iterdir()}, set(PAIR))
        for name, blob in PAIR.items():
            item = path / name
            self.assertEqual(stat.S_IMODE(item.lstat().st_mode), 0o600)
            self.assertEqual(item.stat().st_nlink, 1)
            self.assertFalse(item.is_symlink())
            self.assertEqual(item.read_bytes(), blob)

    def test_owner_and_pair_must_match(self):
        self.refused(host="other-phone")
        self.sources.reverse()
        self.refused()
        self.sources.reverse()
        self.write(self.sources[1], b"z" * 68)
        self.refused()

    def test_sizes_are_fixed_independent_of_manifest(self):
        self.write(self.sources[0], b"abc")
        self.refused()
        self.records[PERSIST] = {
            "size": 3,
            "sha256": hashlib.sha256(b"abc").hexdigest(),
        }
        self.write(self.manifest, json.dumps(self.trust).encode())
        self.refused()

    def test_strict_manifest(self):
        for bad in [
            {**self.trust, "format": True},
            {**self.trust, "format": 2},
            {**self.trust, "files": {**self.records, "extra": {}}},
            {**self.trust, "files": {PERSIST: self.records[PERSIST]}},
            {**self.trust, "files": None},
            {**self.trust, "extra": True},
        ]:
            self.write(self.manifest, json.dumps(bad).encode())
            self.refused()
        duplicate = b'{"owner":"other",' + json.dumps(self.trust).encode()[1:]
        for raw in (duplicate, b"{", b" " * 65536 + json.dumps(self.trust).encode()):
            self.write(self.manifest, raw)
            self.refused()

    def test_input_links_permissions_and_special_files(self):
        saved = self.root / "saved"
        for path in [self.manifest, *self.sources]:
            path.chmod(0o644)
            self.refused()
            path.chmod(0o600)
            saved.hardlink_to(path)
            self.refused()
            path.unlink()
            path.symlink_to(saved)
            self.refused()
            saved.replace(path)
        self.sources[1].unlink()
        os.mkfifo(self.sources[1], 0o600)
        self.refused()

    def test_existing_output_is_never_reused(self):
        self.output.mkdir(mode=0o700)
        self.assertEqual(self.invoke(self.output).returncode, 1)
        self.assertEqual(list(self.output.iterdir()), [])
        (self.output / "state").mkdir(mode=0o700)
        marker = self.output / "state/marker"
        self.write(marker, b"existing")
        self.assertEqual(self.invoke(self.output).returncode, 1)
        self.assertEqual(marker.read_bytes(), b"existing")
        self.assertEqual(list(marker.parent.iterdir()), [marker])

    def test_untrusted_paths(self):
        alias = self.root / "alias"
        alias.symlink_to(self.root, target_is_directory=True)
        public = self.root / "public"
        public.mkdir()
        public.chmod(0o755)
        for path in (
            alias,
            alias / "rehearsal",
            public / "rehearsal",
            public / "../rehearsal",
            Path("rehearsal"),
        ):
            self.assertEqual(self.invoke(path).returncode, 1)
        self.assertFalse(self.output.exists())
        self.assertEqual(list(public.iterdir()), [])
        self.sources[0] = alias / self.sources[0].name
        self.refused()


if __name__ == "__main__":
    unittest.main()

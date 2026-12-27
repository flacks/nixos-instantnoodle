# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise the offline calibration command with synthetic IMX586 captures."""

import hashlib
import json
import os
import stat
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

COMMAND = Path(__file__).with_name("restore_calibration.py")


def digest(data):
    return hashlib.sha256(data).hexdigest()


class RestoreTest(unittest.TestCase):
    def setUp(self):
        scratch = tempfile.TemporaryDirectory()
        self.addCleanup(scratch.cleanup)
        self.root = Path(scratch.name).resolve()
        self.output = self.root / "result"
        self.manifest = self.root / "manifest.json"
        self.inputs = [self.root / n for n in ("af1", "lsc1", "af2", "lsc2")]
        self.af = struct.pack("<hh", 850, 140)
        # Four page separators are part of the capture, including their values.
        point = bytes([255, 255, 255, 255, 0x55])
        self.lsc = (point * 51 + b"\xa5") * 4 + point * 17
        self.prepare(self.af, self.lsc)

    def write(self, path, data):
        path.write_bytes(data)
        path.chmod(0o600)

    def prepare(self, af, lsc):
        for path, data in zip(self.inputs, [af, lsc] * 2):
            self.write(path, data)
        self.record = dict(
            format=1, owner="test-phone", af_sha256=digest(af), lsc_sha256=digest(lsc)
        )
        self.write(self.manifest, json.dumps(self.record).encode())

    def invoke(self, output=None, owner="test-phone"):
        cmd = [
            sys.executable,
            "-IB",
            COMMAND,
            "--check-for",
            owner,
            "--manifest",
            self.manifest,
            *self.inputs,
        ]
        if output is not None:
            cmd.extend(["--output", output])
        return subprocess.run(cmd, capture_output=True, text=True, timeout=5)

    def test_check_and_export(self):
        before = set(self.root.iterdir())
        result = self.invoke()
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "event=camera_calibration_verified\n")
        self.assertEqual(set(self.root.iterdir()), before)
        result = self.invoke(self.output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "event=camera_calibration_exported\n")
        focus = self.output / "camera-calibration.nix"
        shading = self.output / "camera-lsc.json"
        self.assertEqual(set(self.output.iterdir()), {focus, shading})
        self.assertEqual(focus.read_text(), "{ infinity = 140; macro = 850; }\n")
        self.assertEqual(
            json.loads(shading.read_text()),
            {
                "target": "test-phone",
                "sensor": "imx586",
                "lsc": self.lsc.hex(),
                "lsc_sha256": digest(self.lsc),
            },
        )
        self.assertEqual(stat.S_IMODE(self.output.stat().st_mode), 0o700)
        for p in (focus, shading):
            self.assertEqual(stat.S_IMODE(p.stat().st_mode), 0o600)

    def test_archived_pair_requires_the_same_manifest(self):
        self.inputs = self.inputs[:2]
        self.check_refusal(owner="wrong-phone")
        self.write(self.inputs[0], struct.pack("<hh", 852, 142))
        self.check_refusal()
        self.write(self.inputs[0], self.af)
        other_lsc = self.lsc[:-1] + bytes([self.lsc[-1] ^ 0x40])
        self.write(self.inputs[1], other_lsc)
        self.check_refusal()
        self.write(self.inputs[1], self.lsc)
        result = self.invoke(self.output)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(
            (self.output / "camera-calibration.nix").read_text(),
            "{ infinity = 140; macro = 850; }\n",
        )
        self.assertEqual(
            json.loads((self.output / "camera-lsc.json").read_text())["lsc"],
            self.lsc.hex(),
        )

    def test_incomplete_repeat_is_rejected(self):
        self.inputs.pop()
        self.assertNotEqual(self.invoke(self.output).returncode, 0)
        self.assertFalse(self.output.exists())

    def check_refusal(self, **kwargs):
        result = self.invoke(output=self.output, **kwargs)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.stdout)
        self.assertEqual(result.stderr, "event=camera_calibration_refused\n")
        self.assertFalse(self.output.exists())

    def test_manifest_is_strict_and_bound_to_the_owner(self):
        self.check_refusal(owner="another-phone")
        for changes in (
            {"owner": " "},
            {"format": True},
            {"format": 1.0},
            {"format": 2},
            {"extra": "x"},
            {"af_sha256": "0" * 64},
            {"lsc_sha256": digest(self.lsc).upper()},
        ):
            with self.subTest(changes=changes.keys()):
                self.write(self.manifest, json.dumps(self.record | changes).encode())
                self.check_refusal(owner=changes.get("owner", "test-phone"))
        duplicate = b'{"owner":"wrong",' + json.dumps(self.record).encode()[1:]
        for raw in (duplicate, b"\xff", b"[]", b" " * 4097):
            self.write(self.manifest, raw)
            self.check_refusal()

    def test_capture_files_must_be_distinct(self):
        for i in (0, 1):
            with self.subTest(index=i):
                second = self.inputs[i + 2]
                self.inputs[i + 2] = self.inputs[i]
                try:
                    self.check_refusal()
                finally:
                    self.inputs[i + 2] = second

    def test_saved_pair_includes_the_padding_and_both_reads(self):
        # Changing only a skipped byte leaves every decoded coefficient intact.
        altered = self.lsc[:255] + b"\x33" + self.lsc[256:]
        focus = struct.pack("<hh", 823, 112)
        for indexes in ((0,), (1,), (2,), (3,), (0, 2), (1, 3), (0, 1, 2, 3)):
            with self.subTest(indexes=indexes):
                self.prepare(self.af, self.lsc)
                for i in indexes:
                    self.write(self.inputs[i], altered if i % 2 else focus)
                self.check_refusal()

    def test_unusable_measurements_fail_even_with_a_matching_manifest(self):
        for af in (
            self.af[:-1],
            self.af + b"\x00",
            struct.pack("<hh", 1024, 9),
            struct.pack("<hh", 720, -1),
            struct.pack("<hh", 5, 80),
            struct.pack("<hh", 7, 7),
        ):
            self.prepare(af, self.lsc)
            self.check_refusal()
        for table in (self.lsc[:-4], self.lsc + b"\x00", bytes(1109), b"\x01" * 1109):
            self.prepare(self.af, table)
            self.check_refusal()

    def test_private_regular_files_only(self):
        for path in [self.manifest, *self.inputs]:
            with self.subTest(name=path.name):
                path.chmod(0o644)
                self.check_refusal()
                path.chmod(0o600)
        saved = self.root / "saved"
        af = self.inputs[0]
        af.rename(saved)
        af.symlink_to(saved)
        self.check_refusal()
        af.unlink()
        af.hardlink_to(saved)
        self.check_refusal()
        af.unlink()
        os.mkfifo(af, mode=0o600)
        self.check_refusal()
        af.unlink()
        af.mkdir()
        self.check_refusal()

    def test_unsafe_paths_and_existing_destinations(self):
        link = self.root / "link"
        link.symlink_to(self.root)
        af = self.inputs[0]
        for unsafe in (
            Path("af1"),
            link / af.name,
            self.root / ".." / self.root.name / af.name,
        ):
            self.inputs[0] = unsafe
            self.check_refusal()
        self.inputs[0] = af
        for dest in (link / "result", self.root / ".." / self.root.name / "result"):
            self.assertEqual(self.invoke(dest).returncode, 1)
            self.assertFalse(self.output.exists())
        self.root.chmod(0o750)
        self.check_refusal()
        self.root.chmod(0o700)
        self.output.mkdir(mode=0o700)
        self.assertEqual(self.invoke(self.output).returncode, 1)
        self.assertFalse(list(self.output.iterdir()))
        self.output.rmdir()
        self.output.symlink_to(self.root / "missing")
        self.assertEqual(self.invoke(self.output).returncode, 1)
        self.assertTrue(self.output.is_symlink())
        self.assertFalse((self.root / "missing").exists())

    def test_system_paths_fail_before_open(self):
        from unittest.mock import patch

        sys.path.insert(0, str(COMMAND.parent))
        try:
            import restore_calibration as tool
        finally:
            sys.path.pop(0)
        roots = ("/dev", "/nix/store", "/persist", "/sys", "/var/lib", "/vendor")
        with patch.object(os, "open", side_effect=AssertionError("system path opened")):
            for root in roots:
                with self.subTest(root=root), self.assertRaises(ValueError):
                    with tool.parent_fd(Path(root, "unused")):
                        self.fail("system path accepted")


if __name__ == "__main__":
    unittest.main()

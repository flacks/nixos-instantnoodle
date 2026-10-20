"""Exercise rendered offline GPT planners using synthetic regular files only."""
import hashlib
import os
from pathlib import Path
import runpy
import struct
import subprocess
import sys
import tempfile
import unittest


BUILDERS = Path(os.environ["ONEPLUS8_GPT_BUILDERS"])


class GptPlannerTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)

    def programs(self):
        for name, size in [("phone-one", 16), ("phone-two", 32)]:
            yield BUILDERS / f"{name}-build-userdata-{size}g-gpt", size

    def capture(self, program):
        module = runpy.run_path(str(program))
        primary, backup = module["synthetic_baseline"]()
        self.assertEqual(hashlib.sha256(primary).hexdigest(), module["SOURCE_PRIMARY_SHA"])
        self.assertEqual(hashlib.sha256(backup).hexdigest(), module["SOURCE_BACKUP_SHA"])
        (self.root / "primary").write_bytes(primary)
        (self.root / "backup").write_bytes(backup)
        return module, primary, backup

    def command(self, program, module, output="output", **changes):
        args = {
            "primary": str(self.root / "primary"),
            "backup": str(self.root / "backup"),
            "primary-sha256": module["SOURCE_PRIMARY_SHA"],
            "backup-sha256": module["SOURCE_BACKUP_SHA"],
            "output": str(self.root / output),
        } | changes
        argv = [sys.executable, "-I", str(program)]
        for name, value in args.items():
            argv += ["--" + name, value]
        return subprocess.run(argv, text=True, capture_output=True, timeout=10)

    def test_existing_self_tests_for_both_layouts(self):
        for program, _ in self.programs():
            result = subprocess.run([sys.executable, "-I", str(program), "--self-test"],
                                    text=True, capture_output=True, timeout=10)
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertEqual(len(result.stdout.splitlines()), 8)
            self.assertTrue(all(line.endswith("=true") for line in result.stdout.splitlines()))

    def test_cli_changes_only_two_entries_and_preserves_source(self):
        for program, size in self.programs():
            with self.subTest(size=size):
                module, primary, backup = self.capture(program)
                output = f"output-{size}"
                result = self.command(program, module, output)
                self.assertEqual(result.returncode, 0, result.stderr)
                dest = self.root / output
                after = (dest / "lun0-gpt-primary.after.bin").read_bytes()
                self.assertEqual(len(after), len(primary))
                entries = after[8192:12288]
                original_entries = primary[8192:12288]
                changed = [i for i in range(32) if entries[i*128:(i+1)*128] != original_entries[i*128:(i+1)*128]]
                self.assertEqual(changed, [23, 24])
                start, end = struct.unpack_from("<QQ", entries, 23*128 + 32)
                self.assertEqual(start, 4150184)
                self.assertEqual((end-start+1)*4096, size*1024**3)
                linux_start, linux_end = struct.unpack_from("<QQ", entries, 24*128 + 32)
                self.assertEqual(linux_start % 256, 0)
                self.assertGreater(linux_start, end)
                self.assertEqual(linux_end, 30513146)
                self.assertEqual(after[:4096], primary[:4096])
                self.assertEqual(after[4096+92:8192], primary[4096+92:8192])
                self.assertEqual(after[12288:], primary[12288:])
                after_backup = (dest / "lun0-gpt-backup.after.bin").read_bytes()
                entries_lba = struct.unpack_from("<Q", after_backup, 5*4096 + 72)[0]
                offset = (entries_lba - 30513146)*4096
                self.assertEqual(entries, after_backup[offset:offset+4096])
                self.assertIn("DEVICE_WRITES_ENABLED=false", (dest / "TRANSITION_PLAN").read_text())
                for line in (dest / "SHA256SUMS").read_text().splitlines():
                    digest, name = line.split("  ")
                    file = dest / name
                    self.assertEqual(hashlib.sha256(file.read_bytes()).hexdigest(), digest)
                    self.assertEqual(file.stat().st_mode & 0o777, 0o400)
                self.assertEqual((self.root / "primary").read_bytes(), primary)
                self.assertEqual((self.root / "backup").read_bytes(), backup)

    def test_unapproved_capture_is_rejected_before_path_access(self):
        program, _ = next(self.programs())
        module, _, _ = self.capture(program)
        result = self.command(program, module, **{"primary": "/does-not-exist", "primary-sha256": "0"*64})
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("source GPT identity is not the reviewed", result.stderr)
        self.assertFalse((self.root / "output").exists())

    def test_corrupt_capture_and_symlink_are_rejected(self):
        program, _ = next(self.programs())
        module, _, _ = self.capture(program)
        (self.root / "primary").write_bytes(b"corrupt")
        self.assertNotEqual(self.command(program, module).returncode, 0)
        (self.root / "primary").unlink()
        (self.root / "primary").symlink_to(self.root / "backup")
        self.assertNotEqual(self.command(program, module).returncode, 0)
        self.assertFalse((self.root / "output").exists())

    def test_existing_output_is_preserved(self):
        program, _ = next(self.programs())
        module, _, _ = self.capture(program)
        (self.root / "output").mkdir()
        sentinel = self.root / "output/private-sentinel"
        sentinel.write_bytes(b"preserve")
        self.assertNotEqual(self.command(program, module).returncode, 0)
        self.assertEqual(sentinel.read_bytes(), b"preserve")

    def test_correct_capture_with_wrong_expected_disk_is_rejected(self):
        program = BUILDERS / "wrong-disk-build-userdata-16g-gpt"
        module, _, _ = self.capture(program)
        result = self.command(program, module)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("source GPT disk GUID is not the reviewed", result.stderr)
        self.assertFalse((self.root / "output").exists())


if __name__ == "__main__":
    unittest.main(verbosity=2)

import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

from firmware import ELF, PHDR, MAX_SIZE, inspect


class FirmwareTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        self.header = bytearray(ELF.size + 4 * PHDR.size)
        ELF.pack_into(self.header, 0, b"\x7fELF\x02\x01\x01" + bytes(9),
                      3, 183, 1, 0, ELF.size, 0, 0, ELF.size, PHDR.size, 4, 0, 0, 0)
        for i, values in enumerate([
            (0, 0x07000000, 0, 0, 0, len(self.header), 0, 0),
            (0, 0x02200000, 0x1000, 0, 0, 4, 4, 0x1000),
            (1, 5, 0x2000, 0, 0, 8, 16, 0x1000),
            (2, 6, 0x2002, 2, 2, 4, 4, 1),
        ]):
            PHDR.pack_into(self.header, ELF.size + i * PHDR.size, *values)
        self.write_fixture()

    def write_fixture(self):
        self.segments = [bytes(self.header), b"HASH", b"a\x00cdefgh", b"cdef"]
        (self.root / "test.mdt").write_bytes(self.segments[0] + self.segments[1])
        for i, data in enumerate(self.segments):
            (self.root / f"test.b{i:02d}").write_bytes(data)

    def parse(self):
        return inspect(self.root, "test")

    def test_layouts_are_distinct_and_overlap_is_preserved(self):
        report, packed, elf = self.parse()
        self.assertEqual(packed, (self.root / "test.mdt").read_bytes() + b"".join(self.segments))
        self.assertEqual(elf[0x2000:0x2008], self.segments[2])
        self.assertEqual(elf[0x1004:0x2000], bytes(0xffc))
        self.assertNotEqual(report["packed_sha256"], report["analysis_elf_sha256"])
        self.assertFalse(report["signature_verified"])
        self.assertEqual(report["segments"][3]["packed_offset"], len(packed) - 4)

    def test_malformed_headers(self):
        for offset, fmt, value in [(0, "I", 0), (4, "B", 1), (5, "B", 2),
                                   (16, "H", 2), (18, "H", 40), (32, "Q", 65530),
                                   (52, "H", 32), (54, "H", 32), (56, "H", 0),
                                   (56, "H", 101)]:
            with self.subTest(offset=offset, value=value):
                original = self.header[:]
                struct.pack_into("<" + fmt, self.header, offset, value)
                self.write_fixture()
                with self.assertRaises(ValueError):
                    self.parse()
                self.header = original

    def test_truncation_and_segment_size_mismatch(self):
        for name, data in [("test.mdt", b"\x7fELF"), ("test.b02", b"a"),
                           ("test.b02", bytes(9))]:
            with self.subTest(name=name, size=len(data)):
                self.write_fixture()
                (self.root / name).write_bytes(data)
                with self.assertRaises(ValueError):
                    self.parse()

    def test_missing_segment(self):
        (self.root / "test.b03").unlink()
        with self.assertRaises(FileNotFoundError):
            self.parse()

    def test_mdt_header_hash_mismatch(self):
        path = self.root / "test.mdt"
        path.write_bytes(path.read_bytes()[:-1] + b"!")
        with self.assertRaisesRegex(ValueError, "MDT differs"):
            self.parse()

    def test_conflicting_overlap_including_zero_bytes(self):
        for data in (b"zdef", b"\x00def"):
            (self.root / "test.b03").write_bytes(data)
            with self.assertRaisesRegex(ValueError, "conflicting ELF overlap"):
                self.parse()

    def test_invalid_segment_ranges(self):
        for field, value in [(8, MAX_SIZE), (32, MAX_SIZE), (40, 7), (48, 3), (16, 1)]:
            with self.subTest(field=field, value=value):
                original = self.header[:]
                struct.pack_into("<Q", self.header, ELF.size + 2 * PHDR.size + field, value)
                self.write_fixture()
                with self.assertRaises(ValueError):
                    self.parse()
                self.header = original

    def test_names_cannot_escape_directory(self):
        for name in ("../test", "test.mdt", "", "/test", "a" * 64):
            with self.subTest(name=name), self.assertRaises(ValueError):
                inspect(self.root, name)

    def test_cli_dry_run_and_refuse_overwrite(self):
        command = [sys.executable, str(Path(__file__).with_name("firmware.py")), str(self.root), "test"]
        before = sorted(self.root.iterdir())
        result = subprocess.run(command, capture_output=True, text=True, check=True)
        self.assertEqual(json.loads(result.stdout)["application"], "test")
        self.assertEqual(sorted(self.root.iterdir()), before)
        output = self.root / "analysis.elf"
        subprocess.run(command + ["--analysis-elf", str(output)], check=True, capture_output=True)
        original = output.read_bytes()
        result = subprocess.run(command + ["--analysis-elf", str(output)], capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(output.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()

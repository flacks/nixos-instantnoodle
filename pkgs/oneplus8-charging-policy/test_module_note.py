"""Use real ELF objects to check note extraction. Author: Jean Lucas <jean@4ray.co>."""
import gzip
import lzma
from pathlib import Path
import subprocess
import tempfile
import unittest

from module_note import extract_module_note


class ModuleNoteTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.modules = self.root / 'modules'
        self.modules.mkdir()
        self.module = self.modules / 'qcom_smbx.ko'
        subprocess.run(['cc', '-shared', '-Wl,--build-id=sha1', '-x', 'c', '-', '-o', str(self.module)],
                       input=b'int charging_fixture(void) { return 0; }\n', check=True)
        self.output = self.root / 'note'

    def test_extracts_nonempty_gnu_note_from_actual_elf(self):
        extract_module_note(self.modules, self.output)
        data = self.output.read_bytes()
        self.assertEqual(data[:16], b'\x04\0\0\0\x14\0\0\0\x03\0\0\0GNU\0')
        self.assertEqual(len(data), 36)

    def test_xz_and_gzip_preserve_exact_module_note(self):
        extract_module_note(self.modules, self.output)
        expected = self.output.read_bytes()
        original = self.module.read_bytes()
        self.module.unlink()
        for suffix, encode in [('.xz', lzma.compress), ('.gz', gzip.compress)]:
            with self.subTest(suffix=suffix):
                compressed = self.module.with_name(self.module.name + suffix)
                compressed.write_bytes(encode(original))
                self.output.unlink()
                extract_module_note(self.modules, self.output)
                self.assertEqual(self.output.read_bytes(), expected)
                compressed.unlink()

    def test_multiple_modules_are_not_silently_selected(self):
        (self.modules / 'other').mkdir()
        (self.modules / 'other/qcom_smbx.ko').write_bytes(self.module.read_bytes())
        with self.assertRaises(ValueError):
            extract_module_note(self.modules, self.output)
        self.assertFalse(self.output.exists())

    def test_missing_module_does_not_produce_a_note(self):
        self.module.unlink()
        with self.assertRaises(ValueError):
            extract_module_note(self.modules, self.output)
        self.assertFalse(self.output.exists())

    def test_module_without_build_note_does_not_produce_identity(self):
        subprocess.run(['objcopy', '--remove-section=.note.gnu.build-id', str(self.module)], check=True)
        with self.assertRaises(ValueError):
            extract_module_note(self.modules, self.output)
        self.assertFalse(self.output.exists())


if __name__ == '__main__':
    unittest.main()

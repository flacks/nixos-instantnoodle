"""Reject incompatible Android libraries before linking the camera HAL."""
from pathlib import Path
import importlib.util
import struct
import sys
import unittest
sys.dont_write_bytecode = True

class ElfTests(unittest.TestCase):
    def setUp(self):
        path=Path(__file__).with_name('extract-libraries.py')
        self.assertTrue(path.exists(), 'ARM Android link-library extraction is missing')
        spec=importlib.util.spec_from_file_location('extract',path)
        self.module=importlib.util.module_from_spec(spec);spec.loader.exec_module(self.module)

    def test_accepts_only_little_endian_arm32(self):
        header=bytearray(52);header[:7]=b'\x7fELF\x01\x01\x01';struct.pack_into('<H',header,18,40)
        self.assertTrue(self.module.arm32(header))
        for byte,value in [(0,0),(4,2),(5,2),(18,183)]:
            invalid=bytearray(header);invalid[byte]=value
            self.assertFalse(self.module.arm32(invalid))
        self.assertFalse(self.module.arm32(b''))

if __name__=='__main__': unittest.main()

import importlib.util
from pathlib import Path
import sys
import unittest
import xml.etree.ElementTree as ET

sys.dont_write_bytecode = True
spec = importlib.util.spec_from_file_location('camera_config', Path(__file__).with_name('config.py'))
module = importlib.util.module_from_spec(spec)
spec.loader.exec_module(module)


class OrientationTests(unittest.TestCase):
    def test_portrait_sensor_orientation_preserves_other_controls(self):
        source = '<ExternalCamera><Provider/><Device><MaxJpegBufferSize bytes="3145728"/></Device></ExternalCamera>'
        root = ET.fromstring(module.configure(source))
        self.assertEqual(root.find('Device/Orientation').attrib, {'degree': '90'})
        self.assertEqual(root.find('Device/MaxJpegBufferSize').get('bytes'), '3145728')
        self.assertEqual(module.configure(module.configure(source)), module.configure(source))

    def test_ambiguous_device_or_orientation_is_rejected(self):
        for value in ['<ExternalCamera/>', '<ExternalCamera><Device/><Device/></ExternalCamera>',
                      '<ExternalCamera><Device><Orientation/><Orientation/></Device></ExternalCamera>']:
            with self.assertRaises(ValueError): module.configure(value)


if __name__ == '__main__': unittest.main()

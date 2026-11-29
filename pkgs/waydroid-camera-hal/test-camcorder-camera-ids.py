import runpy
from pathlib import Path
import unittest
import xml.etree.ElementTree as ET

configure = runpy.run_path(str(Path(__file__).with_name("camcorder-camera-ids.py")))["configure"]


class CameraIdsTest(unittest.TestCase):
    def test_maps_the_real_relay_pair_and_preserves_other_settings(self):
        xml = '<ExternalCamera><Provider><ignore><id>11</id></ignore></Provider><Device><Orientation degree="90"/></Device></ExternalCamera>'
        result = configure(xml)
        root = ET.fromstring(result)
        offset = int(root.findtext("Provider/CameraIdOffset"))
        self.assertEqual([42 + offset, 43 + offset], [0, 1])
        self.assertEqual(root.findtext("Provider/ignore/id"), "11")
        self.assertEqual(root.find("Device/Orientation").get("degree"), "90")
        self.assertEqual(configure(result), result)

    def test_replaces_existing_single_offset(self):
        root = ET.fromstring(configure('<ExternalCamera><Provider><CameraIdOffset>100</CameraIdOffset></Provider></ExternalCamera>'))
        self.assertEqual([offset.text for offset in root.findall("Provider/CameraIdOffset")], ["-42"])

    def test_rejects_ambiguous_configs(self):
        for xml in ("<ExternalCamera/>", "<ExternalCamera><Provider/><Provider/></ExternalCamera>",
                    "<ExternalCamera><Provider><CameraIdOffset/><CameraIdOffset/></Provider></ExternalCamera>"):
            with self.assertRaises(ValueError):
                configure(xml)


if __name__ == "__main__":
    unittest.main()

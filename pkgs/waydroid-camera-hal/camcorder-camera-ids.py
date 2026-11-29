"""Map the private camera relay nodes to the image's rear/front CamcorderProfile IDs."""
import argparse
from pathlib import Path
import xml.etree.ElementTree as ET


def configure(source):
    root = ET.fromstring(source)
    providers = root.findall("Provider")
    if root.tag != "ExternalCamera" or len(providers) != 1:
        raise ValueError("Expected one external camera provider")
    offsets = providers[0].findall("CameraIdOffset")
    if len(offsets) > 1:
        raise ValueError("Ambiguous external camera ID offset")
    offset = offsets[0] if offsets else ET.SubElement(providers[0], "CameraIdOffset")
    # The provider adds this signed value to /dev/videoN. The image's media
    # profiles use camera 0 for the rear relay (42) and 1 for the front (43).
    offset.text = "-42"
    ET.indent(root)
    return ET.tostring(root, encoding="unicode") + "\n"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    args.output.write_text(configure(args.source.read_text()))

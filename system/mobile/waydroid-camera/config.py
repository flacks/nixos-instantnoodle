"""Configure the physical rear sensor's mounting angle, without rotating pixels."""
from pathlib import Path
import sys
import xml.etree.ElementTree as ET


def configure(source):
    root = ET.fromstring(source)
    devices = root.findall('Device')
    if root.tag != 'ExternalCamera' or len(devices) != 1:
        raise ValueError('Unsupported external camera configuration')
    device = devices[0]
    orientations = device.findall('Orientation')
    if len(orientations) > 1:
        raise ValueError('Ambiguous camera orientation')
    orientation = orientations[0] if orientations else ET.SubElement(device, 'Orientation')
    orientation.set('degree', '90')
    ET.indent(root)
    return ET.tostring(root, encoding='unicode') + '\n'


if __name__ == '__main__':
    Path(sys.argv[2]).write_text(configure(Path(sys.argv[1]).read_text()))

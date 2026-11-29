"""Add the Venus AVC encoder before the image's software codecs."""
import sys
from pathlib import Path
import xml.etree.ElementTree as ET

source, output = map(Path, sys.argv[1:])
tree = ET.parse(source, parser=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)))
root = tree.getroot()
if root.tag != "MediaCodecs" or root.find("Include") is None:
    raise ValueError("Unexpected vendor codec configuration")
name = "OMX.venus.video.encoder.avc"
if any(codec.get("name") == name for codec in root.iter("MediaCodec")):
    raise ValueError("Duplicate Venus encoder declaration")
encoders = ET.Element("Encoders")
codec = ET.SubElement(encoders, "MediaCodec", name=name, type="video/avc")
for attrs in [
    dict(name="size", min="128x128", max="3840x2160"),
    dict(name="alignment", value="2x2"),
    dict(name="block-size", value="16x16"),
    dict(name="block-count", range="64-32400"),
    dict(name="blocks-per-second", range="1-1944000"),
    dict(name="frame-rate", range="1-60"),
    dict(name="bitrate", range="32000-160000000"),
    dict(name="concurrent-instances", max="1"),
]:
    ET.SubElement(codec, "Limit", attrs)
root.insert(list(root).index(root.find("Include")), encoders)
ET.indent(tree, space="    ")
preamble = source.read_bytes().split(b"<MediaCodecs>", 1)[0]
output.write_bytes(preamble + ET.tostring(root, encoding="utf-8") + b"\n")

"""Expose qualified AVC sizes to MediaRecorder and the image's legacy camera 0."""
import argparse
from pathlib import Path
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
parser.add_argument("--fhd", action="store_true")
parser.add_argument("--uhd", action="store_true")
args = parser.parse_args()
root = ET.parse(args.source, parser=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True))).getroot()
cap, = root.findall("VideoEncoderCap[@name='h264']")
cap.attrib.update(maxFrameWidth="3840", maxFrameHeight="2160", maxBitRate="160000000", maxFrameRate="60")
# Android 13's MediaProfiles indexes cameras consecutively when synthesizing
# low/high profiles. Use the image's existing legacy rear-camera entry.
rear, = root.findall("CamcorderProfiles[@cameraId='0']")
for enabled, quality, width, height, bitrate in [
    (args.fhd, "1080p", "1920", "1080", "16000000"),
    (args.uhd, "2160p", "3840", "2160", "48000000"),
]:
    if enabled:
        if rear.find(f"EncoderProfile[@quality='{quality}']") is not None:
            raise ValueError(f"Duplicate vendor profile {quality}")
        profile = ET.SubElement(rear, "EncoderProfile", quality=quality, fileFormat="mp4", duration="60")
        ET.SubElement(profile, "Video", codec="h264", bitRate=bitrate, width=width, height=height, frameRate="30")
        ET.SubElement(profile, "Audio", codec="aac", bitRate="128000", sampleRate="48000", channels="2")
ET.indent(root, space="    ")
preamble = args.source.read_bytes().split(b"<MediaSettings>", 1)[0]
args.output.write_bytes(preamble + ET.tostring(root, encoding="utf-8") + b"\n")

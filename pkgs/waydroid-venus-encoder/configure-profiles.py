"""Publish camcorder profiles for the two Android camera IDs on the qualified image."""
import argparse
from pathlib import Path
import xml.etree.ElementTree as ET


def encoder_profile(quality, mode):
    width, height, fps, bitrate = mode
    profile = ET.Element("EncoderProfile", quality=quality, fileFormat="mp4", duration="60")
    ET.SubElement(profile, "Video", codec="h264", bitRate=str(bitrate), width=str(width),
                  height=str(height), frameRate=str(fps))
    ET.SubElement(profile, "Audio", codec="aac", bitRate="128000", sampleRate="48000", channels="2")
    return profile


def configure(source, output, fhd, uhd, front_fhd=False):
    original = source.read_bytes()
    root = ET.fromstring(original, parser=ET.XMLParser(target=ET.TreeBuilder(insert_comments=True)))
    cap, = root.findall("VideoEncoderCap[@name='h264']")
    cap.attrib.update(maxFrameWidth="3840", maxFrameHeight="2160", maxBitRate="160000000", maxFrameRate="60")

    # These IDs match the camera provider. The stock Android 13 DTD permits 0/1,
    # and MediaProfiles synthesizes aliases by consecutive camera ID.
    blocks = {b.get("cameraId"): b for b in root.findall("CamcorderProfiles")}
    for camera_id, block in blocks.items():
        if camera_id not in {"0", "1"}:
            root.remove(block)

    base = (1280, 960, 15, 4000000)
    rear = []
    fhd_mode = (1920, 1080, 30, 16000000)
    if fhd:
        rear.append(("1080p", fhd_mode))
    if uhd:
        rear.append(("2160p", (3840, 2160, 30, 48000000)))

    front_sd = (640, 480, 15, 2000000)
    front = [("480p", front_sd)]
    if front_fhd:
        front.append(("1080p", fhd_mode))
    for camera_id, lowest, highest, qualities in (
        ("0", base, rear[-1][1] if rear else base, rear),
        ("1", front_sd, fhd_mode if front_fhd else base, front),
    ):
        block = blocks[camera_id]
        # The image includes unrelated sizes such as QCIF/QVGA and a malformed
        # "720p " name. Only advertise actual PRIVATE stream sizes from this HAL.
        for profile in block.findall("EncoderProfile"):
            block.remove(profile)
        modes = [("low", lowest), ("high", highest), *qualities,
                 ("timelapselow", lowest), ("timelapsehigh", highest)]
        for i, (quality, mode) in enumerate(modes):
            block.insert(i, encoder_profile(quality, mode))

    ET.indent(root, space="    ")
    # Retain the qualified image copyright notice. Its embedded legacy DTD
    # contradicts Android 13's external DTD (e.g. only two quality names).
    preamble = original.split(b"<!DOCTYPE", 1)[0].split(b"<MediaSettings", 1)[0]
    output.write_bytes(preamble + ET.tostring(root, encoding="utf-8") + b"\n")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--fhd", action="store_true")
    parser.add_argument("--uhd", action="store_true")
    parser.add_argument("--front-fhd", action="store_true")
    args = parser.parse_args()
    configure(args.source, args.output, args.fhd, args.uhd, args.front_fhd)

#!/usr/bin/env python3
"""Check a portrait AVC recording saved with the Aperture shutter."""
import argparse
import json
import subprocess
from fractions import Fraction
from itertools import pairwise

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("clip")
parser.add_argument("resolution", choices=["1080p", "2160p"])
parser.add_argument("fps", type=int, choices=[30, 60])
args = parser.parse_args()
result = json.loads(subprocess.check_output([
    "ffprobe", "-v", "error", "-select_streams", "v:0", "-show_entries",
    "stream=codec_name,width,height,time_base:stream_side_data=rotation:packet=pts",
    "-of", "json", args.clip,
]))
stream, = result["streams"]
size = (stream["width"], stream["height"])
expected = {"1080p": (1920, 1080), "2160p": (3840, 2160)}
if stream["codec_name"] != "h264" or size != expected[args.resolution]:
    raise SystemExit(f"Unexpected codec or dimensions: {stream['codec_name']} {size}")
if not any(abs(side.get("rotation", 0)) == 90 for side in stream.get("side_data_list", [])):
    raise SystemExit("Expected a portrait rotation matrix")
samples = [int(packet["pts"]) for packet in result["packets"]]
if len(samples) < 2 or any(b <= a for a, b in pairwise(samples)):
    raise SystemExit("Missing or non-increasing sample timestamps")
elapsed = (samples[-1] - samples[0]) * Fraction(stream["time_base"])
rate = (len(samples) - 1) / elapsed
if not args.fps * 0.9 <= rate <= args.fps * 1.1:
    raise SystemExit(f"Measured {float(rate):.2f} fps for a {args.fps} fps request")
subprocess.run([
    "ffmpeg", "-nostdin", "-v", "error", "-xerror", "-i", args.clip,
    "-map", "0:v:0", "-fps_mode", "passthrough", "-enc_time_base:v", "demux",
    "-f", "null", "-",
], check=True)
print(f"{size[0]}×{size[1]}, portrait, {len(samples)} frames, {float(rate):.2f} fps")

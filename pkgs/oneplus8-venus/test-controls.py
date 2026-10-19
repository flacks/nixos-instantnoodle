"""Compile the real control setters and property-entry path without hardware."""
import argparse
import os
from pathlib import Path
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()
source = (args.source / "venc.c").read_text()
start = source.index("static int venc_set_properties(")
end = source.index("\n\tptype = HFI_PROPERTY_CONFIG_FRAME_RATE;", start)
# Stop at the first firmware boundary. Its stub returns an error sentinel,
# proving whether the actual entry path reached it without emulating firmware.
entry = source[start:end] + "\n\treturn 0;\n}\n"
controls = (args.source / "venc_ctrls.c").read_text()
setters = []
for control in ("ENTROPY_MODE", "PROFILE"):
    start = controls.index("\tcase V4L2_CID_MPEG_VIDEO_H264_" + control + ":")
    end = controls.index("\tcase ", start + 1)
    setters.append(controls[start:end])
args.output.mkdir(parents=True, exist_ok=True)
(args.output / "entry.inc").write_text(entry)
(args.output / "setters.inc").write_text("".join(setters))
exe = args.output / "controls-test"
subprocess.run([
    os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
    "-Wno-unused-variable", "-fsanitize=address,undefined", "-g",
    "-I" + str(args.output), str(Path(__file__).with_name("test-controls.c")),
    "-o", str(exe),
], check=True)
subprocess.run([str(exe.resolve())], check=True)

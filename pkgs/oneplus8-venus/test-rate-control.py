"""Exercise the actual Venus property setup before codec-specific properties."""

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
end = source.index("\n\tif (inst->fmt_cap->pixfmt == V4L2_PIX_FMT_H264) {", start)
args.output.mkdir(parents=True, exist_ok=True)
(args.output / "entry.inc").write_text(source[start:end] + "\n\treturn 0;\n}\n")
exe = args.output / "rate-control-test"
subprocess.run(
    [
        os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-Wno-unused-variable", "-fsanitize=address,undefined", "-g",
        "-I" + str(args.output), str(Path(__file__).with_suffix(".c")),
        "-o", str(exe),
    ], check=True,
)
subprocess.run([str(exe.resolve())], check=True)

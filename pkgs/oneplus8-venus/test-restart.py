"""Exercise the actual Venus stop and buffer-queue callbacks with firmware stubs."""

import argparse
import os
from pathlib import Path
import re
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("output", type=Path)
args = parser.parse_args()


def function(source, name):
    match = re.search(r"^(?:static )?void " + name + r"\([^\n]+\n\{.*?^\}", source, re.M | re.S)
    assert match, name
    return match.group()


venc = (args.source / "venc.c").read_text()
helpers = (args.source / "helpers.c").read_text()
header = (args.source / "core.h").read_text()
enum = re.search(r"enum venus_enc_state \{.*?\};", header, re.S)
assert enum
stop = re.search(r"\.stop_streaming = (\w+),", venc).group(1)
entry = enum.group() + "\n"
entry += function(helpers, "venus_helper_vb2_stop_streaming") + "\n"
if stop != "venus_helper_vb2_stop_streaming":
    entry += function(venc, stop) + "\n"
entry += function(venc, "venc_vb2_buf_queue") + "\n"
entry += "#define driver_stop " + stop + "\n"
args.output.mkdir(parents=True, exist_ok=True)
(args.output / "entry.inc").write_text(entry)
exe = args.output / "restart-test"
subprocess.run(
    [
        os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra", "-Werror",
        "-fsanitize=address,undefined", "-g", "-I" + str(args.output),
        str(Path(__file__).with_suffix(".c")), "-o", str(exe),
    ], check=True,
)
subprocess.run([str(exe.resolve())], check=True)

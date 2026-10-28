#!/usr/bin/env python3
"""Exercise the complete mailbox driver with synthetic DMA and APR peers."""

import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--case", action="append")
parser.add_argument("--sanitize", action="store_true")
args = parser.parse_args()
source = re.sub(r"^#include.*\n", "", args.source.read_text(), flags=re.MULTILINE)
harness = Path(__file__).with_suffix(".c").read_text()
assert harness.count("/* MAILBOX SOURCE */") == 1
cases = args.case or ["initial", "default-off", "reconnect", "replacement-pci", "unregistered-pci", "audio-domain", "modem-domain", "audio-translation", "modem-translation", "adsp-reset-before", "pci-remove-before", "adsp-reset-during-ack", "pci-remove-during-ack", "repeated", "recovery-timeout", "vote-failure", "initial-timeout", "initial-adsp-reset", "unrelated-pci-event", "init-bus-failure", "init-driver-failure", "initial-vote-failure"]
with tempfile.TemporaryDirectory(prefix="mailbox-test-", dir=os.environ.get("NIX_BUILD_TOP")) as work:
    c = Path(work) / "test.c"
    exe = Path(work) / "test"
    c.write_text(harness.replace("/* MAILBOX SOURCE */", source))
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-unused-variable"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-g"]
    subprocess.run([*shlex.split(os.environ.get("HOST_CC", "cc")), *flags, str(c), "-o", str(exe)], check=True)
    failed = []
    for case in cases:
        result = subprocess.run([str(exe), case], timeout=10, check=False)
        if result.returncode:
            failed.append(case)
    if failed:
        raise SystemExit("FAIL: " + ", ".join(failed))
print(f"PASS: {len(cases)} complete mailbox-driver cases")

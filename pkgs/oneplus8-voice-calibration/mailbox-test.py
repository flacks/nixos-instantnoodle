#!/usr/bin/env python3
"""Exercise the complete mailbox driver with synthetic DMA and APR peers."""

import argparse
import json
from contextlib import nullcontext
import os
from pathlib import Path
import re
import shlex
import subprocess
import tempfile

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--source", type=Path, required=True)
parser.add_argument("--workdir", type=Path)
parser.add_argument("--case", action="append")
parser.add_argument("--sanitize", action="store_true")
parser.add_argument("--operational", action="store_true")
parser.add_argument("--kernel-source", type=Path)
args = parser.parse_args()
source = re.sub(r"^#include.*\n", "", args.source.read_text(), flags=re.MULTILINE)
harness = Path(__file__).with_suffix(".c").read_text()
assert harness.count("/* MAILBOX SOURCE */") == 1
api = ""
if args.operational:
    if not args.kernel_source:
        parser.error("operational tests require the actual kernel source header")
    api = (args.kernel_source / "include/linux/mhi-recovery-client.h").read_text()
    api = re.sub(r"^#include.*\n", "", api, flags=re.MULTILINE)
    for declaration in ["u64 recovery_generation;", "bool recovery_retired;"]:
        assert declaration in (args.kernel_source / "include/linux/mhi.h").read_text()
harness = harness.replace("/* MHI CLIENT API */", api)
generation_cases = [
    "gen-status", "gen-next", "gen-stale", "gen-zero", "gen-no-runtime", "gen-blocked",
    "gen-detached", "gen-retired", "gen-mismatch", "gen-duplicate", "gen-vote-refusal",
    "gen-operation-refusal", "gen-closure-during-ack", "gen-timeout", "gen-adsp-invalid",
    "gen-repeated", "gen-renew-stale",
]
mailbox_cases = [
    "initial", "fragmented-buddy", "cma-outside-dma32", "cma-prepublish-unwind",
    "default-off", "reconnect", "replacement-pci", "unregistered-pci", "audio-domain",
    "modem-domain", "audio-translation", "modem-translation", "adsp-reset-before",
    "pci-remove-before", "adsp-reset-during-ack", "pci-remove-during-ack", "repeated",
    "recovery-timeout", "vote-failure", "initial-timeout", "initial-adsp-reset",
    "unrelated-pci-event", "init-bus-failure", "init-driver-failure", "initial-vote-failure",
]
cases = args.case or (generation_cases if args.operational else mailbox_cases)
if args.workdir:
    args.workdir.mkdir(parents=True, exist_ok=False)
context = nullcontext(str(args.workdir)) if args.workdir else tempfile.TemporaryDirectory(prefix="mailbox-test-", dir=os.environ.get("NIX_BUILD_TOP"))
with context as work:
    c = Path(work) / "test.c"
    exe = Path(work) / "test"
    c.write_text(harness.replace("/* MAILBOX SOURCE */", source))
    flags = ["-std=gnu11", "-Wall", "-Wextra", "-Werror", "-Wno-unused-function", "-Wno-unused-parameter", "-Wno-unused-variable"]
    if args.operational:
        flags += ["-DONEPLUS8_OPERATIONAL_MODEM"]
    if args.sanitize:
        flags += ["-fsanitize=address,undefined", "-fno-omit-frame-pointer", "-fno-sanitize-recover=all", "-fno-pie", "-no-pie", "-g"]
    subprocess.run([*shlex.split(os.environ.get("HOST_CC", "cc")), *flags, str(c), "-o", str(exe)], check=True)
    failed = []
    for case in cases:
        result = subprocess.run([str(exe), case], timeout=10, check=False, capture_output=True, text=True)
        print(result.stdout, end="")
        if result.returncode:
            print(result.stderr, end="")
        if not result.returncode and args.operational:
            snapshots = [json.loads(line.removeprefix("STATUS:")) for line in result.stdout.splitlines() if line.startswith("STATUS:")]
            assert snapshots
            for value in snapshots:
                assert value["version"] == 1 and value["generation_bound"] is True
                assert type(value["generation"]) is int and type(value["sequence"]) is int
                assert value["sequence"] >= 1 and value["submitted"] is True
                if not value["invalidated"]:
                    assert value["generation"] == value["attempt_generation"] > 0
                    assert value["result"] == 0 and value["permanent_fault"] is False
        if result.returncode:
            failed.append(case)
    if failed:
        raise SystemExit("FAIL: " + ", ".join(failed))
print(f"PASS: {len(cases)} complete mailbox-driver cases")

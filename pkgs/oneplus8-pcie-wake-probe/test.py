#!/usr/bin/env python3
"""Compile the actual module against failure-injecting kernel API doubles."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

source = Path(__file__).resolve().parent
headers = (
    "device.h", "err.h", "gpio/consumer.h", "irq.h", "module.h",
    "mutex.h", "of.h", "of_platform.h", "platform_device.h", "pm.h", "pm_wakeup.h",
    "pm_wakeirq.h", "string.h", "suspend.h",
)
with tempfile.TemporaryDirectory(prefix="pcie-wake-test-") as directory:
    root = Path(directory)
    for header in headers:
        path = root / "linux" / header
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text('#include "kernel-shim.h"\n')
    command = shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-I" + str(root),
        "-I" + str(source), str(source / "test.c"), "-o", str(root / "test"),
    ]
    subprocess.run(command, check=True)
    subprocess.run([str(root / "test")], check=True)

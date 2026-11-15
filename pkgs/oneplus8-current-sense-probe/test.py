#!/usr/bin/env python3
"""Exercise the actual bounded register transaction, including uncertain writes."""
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

here = Path(__file__).resolve().parent
assert (here / "transaction.h").exists(), "Missing bounded current-sense transaction"
with tempfile.TemporaryDirectory() as work:
    binary = Path(work) / "transaction-test"
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + [
        "-std=c11", "-Wall", "-Wextra", "-Werror", "-O2", "-fsanitize=undefined",
        str(here / "transaction-test.c"), "-o", str(binary),
    ], check=True)
    subprocess.run([str(binary)], check=True)

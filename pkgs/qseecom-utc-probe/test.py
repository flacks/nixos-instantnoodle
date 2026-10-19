"""Exercise the actual probe's ownership and callback paths with a mock SCM.

No hardware is accessed. Compile in RAM; retain no generated build files.
"""
from pathlib import Path
import os
import subprocess
import tempfile

here = Path(__file__).parent
probe = "\n".join(line for line in (here / "probe.c").read_text().splitlines()
                  if not line.startswith("#include"))
with tempfile.TemporaryDirectory(prefix="qseecom-utc-test-") as scratch:
    src = Path(scratch) / "test.c"
    exe = Path(scratch) / "test"
    harness = (here / "test-harness.c").read_text()
    src.write_text(harness.replace("/* PROBE_SOURCE */", probe))
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                    "-Werror", "-Wno-unused-parameter", "-Wno-unused-variable",
                    str(src), "-o", str(exe)], check=True)
    subprocess.run([str(exe)], check=True)

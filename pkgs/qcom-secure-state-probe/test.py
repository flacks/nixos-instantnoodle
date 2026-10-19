"""Exercise the actual read-only probe with a mock SCM; compile/run in RAM."""
from pathlib import Path
import os
import subprocess
import tempfile

here = Path(__file__).resolve().parent
with tempfile.TemporaryDirectory(prefix="qcom-secure-state-test-") as scratch:
    source = Path(scratch) / "test.c"
    executable = Path(scratch) / "test"
    source.write_text((here / "test-harness.c").read_text().replace(
        "/* PROBE_SOURCE */", (here / "probe.c").read_text()))
    subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                    "-Werror", "-Wno-unused-parameter", "-pthread",
                    str(source), "-o", str(executable)], check=True)
    subprocess.run([str(executable)], check=True)

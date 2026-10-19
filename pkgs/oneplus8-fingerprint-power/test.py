"""Exercise actual power ownership logic with GPIO/SCM doubles."""

from pathlib import Path
import os
import subprocess
import tempfile

here = Path(__file__).parent
source = "\n".join(
    line
    for line in (here / "power.c").read_text().splitlines()
    if not line.startswith("#include")
)
source = source.split("static const struct file_operations")[0]
harness = (here / "test.c").read_text().replace("/* POWER_SOURCE */", source)
with tempfile.TemporaryDirectory(
    dir=os.environ.get("NIX_BUILD_TOP", "/dev/shm"), prefix="fp-power-"
) as d:
    code, binary = Path(d) / "test.c", Path(d) / "test"
    code.write_text(harness)
    subprocess.run(
        [
            os.environ.get("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-Wno-unused-parameter",
            "-fsanitize=undefined",
            "-fno-sanitize-recover=all",
            str(code),
            "-o",
            str(binary),
        ],
        env=dict(os.environ, TMPDIR=d),
        check=True,
    )
    subprocess.run([str(binary)], check=True)

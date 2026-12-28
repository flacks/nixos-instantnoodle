"""Exercise the clock experiment with simulated clock and regulator providers."""

import os
import shlex
import subprocess
import tempfile
from pathlib import Path

src = Path(__file__).resolve().parent
headers = (
    "clk",
    "clk-provider",
    "delay",
    "device",
    "err",
    "module",
    "of",
    "of_platform",
    "platform_device",
    "pm_runtime",
    "regulator/consumer",
    "string",
    "suspend",
)
with tempfile.TemporaryDirectory(prefix="nfc-clock-") as directory:
    tmp = Path(directory)
    (tmp / "linux/regulator").mkdir(parents=True)
    for header in headers:
        (tmp / f"linux/{header}.h").touch()
    (tmp / "soc/qcom").mkdir(parents=True)
    (tmp / "soc/qcom/cmd-db.h").touch()
    bindings = tmp / "dt-bindings/clock"
    bindings.mkdir(parents=True)
    (bindings / "qcom,rpmh.h").write_text(
        "#define RPMH_LN_BB_CLK3 4\n#define RPMH_LN_BB_CLK3_A 5\n"
    )
    cc = shlex.split(os.environ.get("CC", "cc"))
    for name in ("test", "test_supply"):
        subprocess.run(
            [
                *cc,
                "-std=c11",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-Wno-unused-parameter",
                "-UNDEBUG",
                "-I" + directory,
                str(src / f"{name}.c"),
                "-o",
                str(tmp / name),
            ],
            check=True,
        )
        subprocess.run([str(tmp / name)], check=True)

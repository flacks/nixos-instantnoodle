"""Exercise the real camera probe/common PM path with counted kernel boundaries.

This is an ownership/error-unwind fixture, not a genpd/hardware simulator.
A native kernel compile and camera/idle qualification remain mandatory.
"""
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:int|void) " + name + r"\(", source, re.M)
    if not match:
        raise ValueError("Missing function: " + name)
    end = source.index("\n}", match.start()) + 2
    return source[match.start():end]


def declaration(source, name):
    match = re.search(r"^static [^;\n]+\b" + name + r"(?:\[\])? = \{", source, re.M)
    if not match:
        return ""
    return source[match.start():source.index("\n};", match.start()) + 3]


def main():
    root = Path(sys.argv[1])
    cam = (root / "drivers/clk/qcom/camcc-sm8250.c").read_text()
    common = (root / "drivers/clk/qcom/common.c").read_text()
    # Preserve the exact descriptor and driver-data initializers. The unused
    # clock/GDSC definitions are stand-ins; critical registration is counted.
    data = []
    for i in range(5):
        pll = declaration(cam, f"cam_cc_pll{i}")
        config = re.search(r"\.config = (&cam_cc_pll[0-4]_config)", pll)
        data.append(f"static int cam_cc_pll{i}_config;")
        data.append(f"static struct clk_alpha_pll cam_cc_pll{i} = {{"
                    f".config = {config[1] if config else 'NULL'}, .regs = (void *)1, "
                    f".clkr.hw.init = &(struct clk_init_data){{.name = \"pll{i}\"}}}};")
    for name in ("cam_cc_sm8250_plls", "cam_cc_sm8250_critical_cbcrs",
                 "cam_cc_sm8250_driver_data", "cam_cc_sm8250_desc"):
        data.append(declaration(cam, name))
    critical = len(re.findall(r"\bCLK_IS_CRITICAL\b", cam))
    helpers = "\n".join(function(common, name) for name in (
        "qcom_cc_clk_pll_configure", "qcom_cc_clk_regs_configure",
        "qcom_cc_really_probe", "qcom_cc_probe"))
    probe = function(cam, "cam_cc_sm8250_probe")
    harness = Path(__file__).with_suffix(".c").read_text()
    text = harness.replace("/* CRITICAL COUNT */", f"#define CRITICAL_COUNT {critical}")
    text = text.replace("/* DRIVER DATA */", "\n".join(data))
    text = text.replace("/* COMMON AND PROBE */", helpers + "\n" + probe)
    with tempfile.TemporaryDirectory(prefix="camcc-runtime-") as tmp:
        c, exe = Path(tmp)/"test.c", Path(tmp)/"test"
        c.write_text(text)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-function", "-Wno-unused-parameter",
                        "-Wno-unused-variable", "-Wno-sign-compare", str(c), "-o", str(exe)], check=True)
        # Each fresh process models a fresh device probe; devres removal and
        # actual domain/clock gating are intentionally not modeled here.
        failures = []
        for case in ("success", "map", "alloc", "attach", "enable", "resume",
                     "reset", "gdsc-alloc", "gdsc", "action", "clock", "provider", "icc"):
            r = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=5)
            print(case + ": " + r.stdout.strip())
            if r.returncode:
                failures.append(case)
        if failures:
            raise SystemExit("FAIL: " + ", ".join(failures))
    print("PASS: PM covers PLL/branch/provider setup and releases the probe reference on success/errors")


if __name__ == "__main__":
    main()

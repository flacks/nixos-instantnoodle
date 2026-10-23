"""Check LPASS probe readiness, vote cleanup and MMIO clock-error handling."""

import os
from pathlib import Path
import runpy
import subprocess
import sys
import tempfile

function = runpy.run_path(str(Path(__file__).with_name("lpass-idle-clocks.py")))["function"]


def main():
    root = Path(sys.argv[1])
    source = (root / "drivers/pinctrl/qcom/pinctrl-lpass-lpi.c").read_text()
    core = (root / "drivers/base/power/clock_ops.c").read_text()
    callbacks = "\n".join(function(source, name) for name in (
        "lpass_lpi_runtime_suspend", "lpass_lpi_runtime_resume",
        "lpass_lpi_pm_disable",
        "lpi_gpio_reg", "lpi_gpio_read_reg", "lpi_gpio_read", "lpi_pinctrl_probe",
    ))
    if not function(source, "lpass_lpi_runtime_resume"):
        # The upstream SoC callbacks point directly at these PM-clock helpers.
        callbacks = "\n".join(function(core, name) for name in (
            "__pm_clk_enable", "pm_clk_resume",
        )) + "\n" + """
static int lpass_lpi_runtime_resume(struct device *dev) { return pm_clk_resume(dev); }
static int lpass_lpi_runtime_suspend(struct device *dev) {
    struct lpi_pinctrl *p = dev->data;
    clk_bulk_disable_unprepare(MAX_LPI_NUM_CLKS, p->clks);
    return 0;
}
static void lpass_lpi_pm_disable(void *data) { pm_runtime_disable(data); }
""" + callbacks
    harness = Path(__file__).with_suffix(".c").read_text()
    with tempfile.TemporaryDirectory(prefix="lpass-pinctrl-clocks-") as work:
        c, exe = Path(work) / "test.c", Path(work) / "test"
        c.write_text(harness.replace("/* DRIVER FUNCTIONS */", callbacks))
        subprocess.run([
            os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
            "-Werror", "-Wno-unused-function", str(c), "-o", str(exe),
        ], check=True)
        failures = []
        for case in ("normal", "core-error", "audio-error",
                     "cleanup-active", "cleanup-idle",
                     "reprobe-core-error", "reprobe-audio-error",
                     "probe-ready", "probe-core-error", "probe-audio-error",
                     "probe-pinctrl-error", "probe-groups-error", "probe-gpio-error"):
            p = subprocess.run([str(exe), case], timeout=5)
            if p.returncode:
                failures.append(case)
        if failures:
            raise SystemExit("FAIL: " + ", ".join(failures))
    print("PASS: pinctrl clock errors suppress MMIO/publication; probe, cleanup and retry balance votes")


if __name__ == "__main__":
    main()

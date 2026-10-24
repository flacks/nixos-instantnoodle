"""Run the actual DSI clock callbacks and force-PM helpers at counted boundaries.

This checks ownership and unwind, not CCF concurrency, genpd or hardware sleep.
The normal-clock runtime callbacks must not acquire the CCF prepare lock.
"""
import os
from pathlib import Path
import re
import resource
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:int|void|bool) " + name + r"\(", source, re.M)
    if not match:
        raise ValueError("Missing function: " + name)
    return source[match.start():source.index("\n}", match.start()) + 2]


def main():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    root = Path(sys.argv[1])
    phy = (root / "drivers/gpu/drm/msm/dsi/phy/dsi_phy.c").read_text()
    header = (root / "drivers/gpu/drm/msm/dsi/phy/dsi_phy.h").read_text()
    runtime = (root / "drivers/base/power/runtime.c").read_text()
    ops = phy[phy.index("static const struct dev_pm_ops dsi_phy_pm_ops"):
              phy.index("static struct platform_driver dsi_phy_platform_driver")]
    assert "RUNTIME_PM_OPS(dsi_phy_runtime_suspend, dsi_phy_runtime_resume, NULL)" in ops
    assert "LATE_SYSTEM_SLEEP_PM_OPS(dsi_phy_suspend_late, dsi_phy_resume_early)" in ops
    assert ".pm = pm_ptr(&dsi_phy_pm_ops)" in phy
    fields = []
    for name in ("ahb_clk", "ahb_clk_prepared", "ahb_clk_enabled"):
        match = re.search(r"^\s*(?:struct clk \*|bool )" + name + r";", header, re.M)
        assert match, name
        fields.append(match[0].strip())
    callbacks = "\n".join(function(phy, name) for name in (
        "dsi_phy_prepare_ahb_clk", "dsi_phy_unprepare_ahb_clk",
        "dsi_phy_runtime_suspend", "dsi_phy_runtime_resume",
        "dsi_phy_suspend_late", "dsi_phy_resume_early", "dsi_phy_release_ahb_clk"))
    core = "\n".join(function(runtime, name) for name in (
        "pm_runtime_need_not_resume", "pm_runtime_force_suspend", "pm_runtime_force_resume"))
    fixture = Path(__file__).with_suffix(".c").read_text()
    fixture = fixture.replace("/* PHY FIELDS */", "\n".join(fields))
    fixture = fixture.replace("/* PM CORE */", core)
    fixture = fixture.replace("/* PHY CALLBACKS */", callbacks)
    fixture = fixture.replace("/* PHY PROBE */", function(phy, "dsi_phy_driver_probe"))
    cases = ("runtime", "sleep-idle", "sleep-active", "sleep-unused", "sleep-abort",
             "suspend-error", "resume-prepare-error", "resume-active-prepare-error",
             "resume-enable-error", "cleanup-active",
             "cleanup-idle", "prepare-idempotent", "always-runtime", "always-sleep",
             "always-prepare-error", "always-enable-error", "always-cleanup",
             "probe", "probe-get", "probe-prepare", "probe-action", "probe-enable",
             "probe-pll", "probe-provider")
    with tempfile.TemporaryDirectory(prefix="dsi-phy-sleep-") as tmp:
        c, exe = Path(tmp) / "test.c", Path(tmp) / "test"
        c.write_text(fixture)
        subprocess.run([os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-function", "-Wno-unused-parameter",
                        str(c), "-o", str(exe)], check=True)
        failed = []
        for case in cases:
            result = subprocess.run([str(exe), case], capture_output=True, text=True, timeout=5)
            print(case + ": " + (result.stdout + result.stderr).strip())
            if result.returncode:
                failed.append(case)
        if failed:
            raise SystemExit("FAIL: " + ", ".join(failed))
    print("PASS: 24 actual-source clock ownership/force-PM/probe cases")


if __name__ == "__main__":
    main()

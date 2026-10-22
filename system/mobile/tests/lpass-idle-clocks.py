"""Exercise actual LPASS macro PM callbacks with counted clocks and failures."""

import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile


def function(source, name):
    match = re.search(r"^(?:static )?(?:inline )?(?:int|void|bool)[^\n;{}=]*\b" + name + r"\(", source, re.M)
    if match is None:
        return ""
    return source[match.start() : source.index("\n}", match.end()) + 2]


def main():
    root = Path(sys.argv[1])
    harness = Path(__file__).with_suffix(".c").read_text()
    failures = []
    for kind in ("rx", "tx", "va"):
        source = (root / f"sound/soc/codecs/lpass-{kind}-macro.c").read_text()
        names = (
            f"{kind}_macro_disable_clocks",
            f"{kind}_macro_enable_clocks",
            f"{kind}_macro_runtime_suspend",
            f"{kind}_macro_runtime_resume",
            f"{kind}_macro_pm_disable",
        )
        callbacks = "\n\n".join(function(source, name) for name in names)
        assert function(source, names[2]) and function(source, names[3])
        if not function(source, names[-1]):
            # The proposed upstream conversion only registers this core action.
            core = (root / "drivers/base/power/runtime.c").read_text()
            callbacks += "\n" + function(core, "pm_runtime_disable_action").replace(
                "pm_runtime_disable_action", f"{kind}_macro_pm_disable"
            )
        cases = ["idle", "cycles", "shared", "clock-errors", "cache-error",
                 "remove-active", "remove-idle", "reprobe-clock", "reprobe-cache"]
        lifecycle = ""
        if kind in ("tx", "va"):
            # Model driver-core order (remove, then reverse devres release),
            # compiling the real callbacks and preserving probe action order.
            # This does not execute the complete probe or component teardown.
            probe = function(source, f"{kind}_macro_probe")
            actions = re.findall(
                r"devm_add_action_or_reset\(dev,\s*(\w+),\s*([^;]+)\);", probe
            )
            assert actions, "runtime cleanup action missing"
            for action, _ in actions:
                if action != names[-1]:
                    callbacks += "\n" + function(source, action)
            remove = re.search(r"\.remove\s*=\s*(\w+)", source)
            if remove:
                callbacks += "\n" + function(source, remove[1])
                remove_call = f"{remove[1]}(pdev);"
            else:
                remove_call = "(void)pdev;"
            registrations = "\n".join(
                f"    devm_add_action_or_reset(dev, {action}, {arg});"
                for action, arg in actions
            )
            # The final err label is used after a failed runtime resume. Actual
            # PM failure has already unwound clocks; devres still owns PM state.
            error_tail = probe.split("\nerr:\n")[-1]
            assert error_tail != probe
            lifecycle = f"""
static void register_cleanup(struct device *dev)
{{
    struct {kind}_macro *{kind} = dev_get_drvdata(dev);
    (void){kind};
{registrations}
}}
static void remove_driver(struct platform_device *pdev) {{ {remove_call} }}
static int probe_error(struct device *dev)
{{
    struct {kind}_macro *{kind} = dev_get_drvdata(dev);
    int ret = -5;
    (void){kind};
{error_tail}
"""
            cases += ["devres-active", "devres-idle", "probe-error"]
        else:
            lifecycle = """
static void register_cleanup(struct device *dev) { (void)dev; }
static void remove_driver(struct platform_device *pdev) { (void)pdev; }
static int probe_error(struct device *dev) { (void)dev; return -5; }
"""
        callbacks += "\n" + lifecycle
        callbacks = callbacks.replace(f"{kind}_macro", "macro")
        with tempfile.TemporaryDirectory(prefix=f"lpass-{kind}-clocks-") as work:
            c, exe = Path(work) / "test.c", Path(work) / "test"
            c.write_text(harness.replace("/* DRIVER FUNCTIONS */", callbacks))
            subprocess.run(
                [os.environ.get("CC", "cc"), "-std=gnu11", "-Wall", "-Wextra",
                 "-Werror", "-Wno-unused-function", str(c), "-o", str(exe)],
                check=True,
            )
            for case in cases:
                result = subprocess.run([str(exe), kind, case], timeout=5)
                if result.returncode:
                    failures.append(f"{kind}/{case}")
    if failures:
        raise SystemExit("FAIL: " + ", ".join(failures))
    print("PASS: RX/TX/VA idle votes, 100 cycles, shared owners, failure unwind, reprobe and devres/domain order")


if __name__ == "__main__":
    main()

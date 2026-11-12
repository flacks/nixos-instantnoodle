"""Exercise extracted ath11k suspend C; hardware/PM primitives are mocked.

Author: Jean Lucas <jean@4ray.co>. No device access.
"""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def function(source, name, optional=False):
    match = re.search(r"(?m)^(?:static\s+)?(?:__maybe_unused\s+)?(?:inline\s+)?"
                      r"(?:int|bool)\s+" + re.escape(name) + r"\([^;]*?\)\n\{", source)
    if match is None:
        if optional:
            return ""
        raise ValueError(f"missing function {name}")
    start = match.start()
    return source[start:source.index("\n}", start) + 2]


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("source", type=Path)
parser.add_argument("--layer", choices=("pci", "core", "all"), default="all")
parser.add_argument("--require-candidate", action="store_true")
parser.add_argument("--output", type=Path)
args = parser.parse_args()
root = args.source / "drivers/net/wireless/ath/ath11k"
sources = {name: (root / name).read_text() for name in ("pci.c", "core.c", "core.h", "dp_rx.c")}
policy = function(sources["core.h"], "ath11k_strict_s2idle", optional=True)
match = function(sources["pci.c"], "ath11k_pci_strict_s2idle_match", optional=True)
gate = function(sources["core.c"], "ath11k_core_prepare_suspend", optional=True)
if args.require_candidate and not all((policy, match, gate)):
    raise SystemExit("candidate policy/match/preparation gate absent")
template = Path(__file__).with_suffix(".c").read_text()
layers = ("pci", "core") if args.layer == "all" else (args.layer,)
with tempfile.TemporaryDirectory(prefix="ath11k-strict-", dir=os.environ.get("NIX_BUILD_TOP")) as temporary:
    out = args.output or Path(temporary)
    out.mkdir(parents=True, exist_ok=True)
    for layer in layers:
        if layer == "pci":
            ready = function(sources["pci.c"], "ath11k_pci_resume_ready", optional=True)
            callbacks = "\n\n".join(function(sources["pci.c"], name) for name in (
                "ath11k_pci_pm_suspend", "ath11k_pci_pm_suspend_late",
                "ath11k_pci_pm_resume", "ath11k_pci_pm_resume_early"))
            body = policy + "\n" + match + "\n" + ready + "\n" + callbacks
        else:
            names = ("ath11k_core_continue_suspend_resume", "ath11k_core_suspend_default",
                     "ath11k_core_suspend", "ath11k_core_suspend_late", "ath11k_core_resume_early",
                     "ath11k_core_resume_default", "ath11k_core_resume")
            body = policy + "\n" + function(sources["core.c"], names[0]) + "\n" + gate
            body += "\n" + "\n".join(function(sources["dp_rx.c"], name) for name in (
                "ath11k_dp_rx_pktlog_start", "ath11k_dp_rx_pktlog_stop"))
            body += "\n" + "\n\n".join(function(sources["core.c"], name) for name in names[1:])
        defines = f"#define LAYER_{layer.upper()}\n"
        if match:
            defines += "#define HAVE_MATCH\n"
        if policy:
            defines += "#define HAVE_POLICY\n"
        code = defines + template.replace("/* ACTUAL FUNCTIONS */", body)
        c, binary = out / f"{layer}.c", out / layer
        c.write_text(code)
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g",
                        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-fno-omit-frame-pointer", str(c), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=10)
        (out / f"{layer}.log").write_text(result.stdout + result.stderr)
        print(result.stdout + result.stderr, end="")
        if result.returncode:
            raise SystemExit(result.returncode)

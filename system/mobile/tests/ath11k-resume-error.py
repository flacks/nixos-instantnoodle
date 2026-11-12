"""Exercise actual ath11k PCI PM callbacks with mocked PCI/core primitives.

Author: Jean Lucas <jean@4ray.co>. No device access.
"""
import argparse
import json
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
parser.add_argument("--require-candidate", action="store_true")
parser.add_argument("--mutations", action="store_true")
parser.add_argument("--output", type=Path)
args = parser.parse_args()
root = args.source / "drivers/net/wireless/ath/ath11k"
pci = (root / "pci.c").read_text()
policy = function((root / "core.h").read_text(), "ath11k_strict_s2idle")
ready = function(pci, "ath11k_pci_resume_ready", optional=True)
if args.require_candidate and (not ready or
                              not re.search(r"\bint\s+resume_error\s*;", (root / "pci.h").read_text())):
    raise SystemExit("candidate readiness helper or PCI resume error field absent")
body = policy + "\n" + ready + "\n"
body += "\n\n".join(function(pci, name) for name in (
    "ath11k_pci_pm_suspend", "ath11k_pci_pm_suspend_late",
    "ath11k_pci_pm_resume", "ath11k_pci_pm_resume_early"))
template = Path(__file__).with_suffix(".c").read_text()


def replace_once(source, old, new):
    if source.count(old) != 1:
        raise ValueError(f"mutation expected exactly one match: {old!r}")
    return source.replace(old, new, 1)


variants = [("candidate", body)]
if args.mutations:
    if not ready:
        raise SystemExit("mutations require candidate readiness helper")
    for label, old, new in (
        ("skip-preflight", "if (ath11k_strict_s2idle(ab)) {", "if (false && ath11k_strict_s2idle(ab)) {"),
        ("wrong-target-policy", "if (ath11k_strict_s2idle(ab)) {", "if (ab->strict_s2idle) {"),
        ("missing-d0", "if (pdev->current_state != PCI_D0)", "if (false && pdev->current_state != PCI_D0)"),
        ("ignored-id-error", "if (pci_read_config_dword(pdev, PCI_VENDOR_ID, &id))", "if (pci_read_config_dword(pdev, PCI_VENDOR_ID, &id) && false)"),
        ("ignored-identity", "if (id != ((u32)pdev->device << 16 | pdev->vendor))", "if (false && id != ((u32)pdev->device << 16 | pdev->vendor))"),
        ("ignored-command-error", "if (pci_read_config_word(pdev, PCI_COMMAND, &command))", "if (pci_read_config_word(pdev, PCI_COMMAND, &command) && false)"),
        ("all-ones-command", "command == 0xffff ||\n\t    ", ""),
        ("unlatched-core-error", "\t\tif (ath11k_strict_s2idle(ab))\n\t\t\tab_pci->resume_error = ret;\n", ""),
    ):
        variants.append((label, replace_once(body, old, new)))
    for label, mask in (("missing-memory", "PCI_COMMAND_MASTER"),
                        ("missing-master", "PCI_COMMAND_MEMORY")):
        changed = ready.replace("PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER", mask)
        variants.append((label, replace_once(body, ready, changed)))
    early = function(pci, "ath11k_pci_pm_resume_early")
    variants.append(("unlatched-preflight", replace_once(
        body, early, replace_once(early, "\t\t\tab_pci->resume_error = ret;\n\t\t\tath11k_warn", "\t\t\tath11k_warn"))))
    latch = "\tif (ab_pci->resume_error)\n\t\treturn ab_pci->resume_error;\n"
    for name in ("suspend", "suspend_late", "resume", "resume_early"):
        callback = function(pci, "ath11k_pci_pm_" + name)
        variants.append(("missing-latch-" + name, replace_once(
            body, callback, replace_once(callback, latch,
                latch.replace("if (ab_pci", "if (false && ab_pci")))))
    if body.count(latch) != 4:
        raise ValueError("expected latch in all four PM callbacks")
    variants.append(("target-clears-latch", body.replace(
        "if (ab_pci->resume_error)", "if (ab_pci->resume_error && ath11k_strict_s2idle(ab))")))

with tempfile.TemporaryDirectory(prefix="ath11k-resume-", dir=os.environ.get("NIX_BUILD_TOP")) as temporary:
    out = args.output or Path(temporary)
    out.mkdir(parents=True, exist_ok=True)
    results = []
    for label, actual in variants:
        directory = out if label == "candidate" else out / "mutations" / label
        directory.mkdir(parents=True, exist_ok=True)
        c, binary = directory / "pci.c", directory / "pci"
        c.write_text(template.replace("/* ACTUAL FUNCTIONS */", actual))
        subprocess.run([os.environ.get("CC", "cc"), "-std=c11", "-O1", "-g",
                        "-Wall", "-Wextra", "-Werror", "-fsanitize=address,undefined",
                        "-fno-omit-frame-pointer", str(c), "-o", str(binary)], check=True)
        result = subprocess.run([str(binary)], text=True, capture_output=True, timeout=10)
        log = result.stdout + result.stderr
        (directory / "pci.log").write_text(log)
        results.append({"variant": label, "returncode": result.returncode, "log": log})
        (out / "results.json").write_text(json.dumps(results, indent=2) + "\n")
        if label == "candidate":
            print(log, end="")
            if result.returncode:
                raise SystemExit(result.returncode)
        elif result.returncode != 1 or ": got " not in log or ", expected " not in log:
            raise SystemExit(f"mutation {label} did not fail with a behavioral assertion: {log}")
        else:
            print(f"REJECTED mutation {label}")

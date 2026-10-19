#!/usr/bin/env python3
"""Require every strong module import to be exported by the exact full build."""
from pathlib import Path
import subprocess
import sys

module, symvers = map(Path, sys.argv[1:])
exports = {line.split()[1] for line in symvers.read_text().splitlines()}
symbols = subprocess.check_output(["nm", "-u", str(module)], text=True)
imports = {line.split()[-1] for line in symbols.splitlines() if line.split()[0] == "U"}
required = {
    "lock_system_sleep", "unlock_system_sleep", "gpiod_get", "gpiod_put",
    "gpiod_to_irq", "irq_set_irq_type", "dev_pm_set_dedicated_wake_irq",
    "dev_pm_clear_wake_irq", "__devm_add_action", "devm_release_action",
    "platform_device_alloc", "platform_device_add", "platform_device_put",
    "platform_device_unregister", "mutex_lock", "mutex_unlock", "irq_get_irq_data",
}
if required - imports:
    raise SystemExit("Missing expected imports: " + repr(sorted(required - imports)))
if imports - exports:
    raise SystemExit("Not exported by exact kernel: " + repr(sorted(imports - exports)))
print(f"PCIe wake module: {len(imports)} strong imports resolve in exact full-build symvers")

"""Check actual Kbuild output against the exact full native kernel build."""
from pathlib import Path
import json
import subprocess
import sys

module, baseline = map(Path, sys.argv[1:])
raw = module.read_bytes()
assert raw[:4] == b"\x7fELF" and raw[4:6] == b"\x02\x01"
assert int.from_bytes(raw[18:20], "little") == 183, "Not AArch64"


def info(path, field):
    return subprocess.check_output(["modinfo", "-F", field, str(path)], text=True).strip()


vermagic = info(module, "vermagic")
assert vermagic and vermagic == info(baseline, "vermagic"), "Different kernel ABI"
assert not info(module, "alias"), "Test helper must never autoload"
symbols = subprocess.check_output(["nm", "-u", str(module)], text=True)
imports = {line.split()[-1] for line in symbols.splitlines()}
mhi = {name for name in imports if name.startswith("mhi_")}
assert mhi == {"mhi_recovery_operation_get", "mhi_recovery_operation_put",
               "mhi_recovery_blocked", "mhi_recovery_context_generation",
               "mhi_recovery_request_generation"}, mhi
assert not imports & {"pci_reset_function", "pci_reset_bus", "pci_stop_and_remove_bus_device",
                      "mhi_soc_reset", "mhi_force_rddm_mode", "mhi_power_down"}, imports
print(json.dumps(dict(arm64=True, vermagic=vermagic, autoload_aliases=False,
                      mhi_imports=sorted(mhi), dependencies=info(module, "depends"))))

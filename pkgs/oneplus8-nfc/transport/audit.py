# SPDX-License-Identifier: GPL-2.0
"""Check the observer's entire undefined symbol set against built-in exports."""

import subprocess
import sys
from pathlib import Path

module, symvers = map(Path, sys.argv[1:])
header = module.read_bytes()[:20]
if header[:6] != b"\x7fELF\x02\x01" or header[16:20] != b"\x01\x00\xb7\x00":
    raise SystemExit("Expected a little-endian AArch64 relocatable object")

required = {
    "device_for_each_child",
    "device_is_bound",
    "i2c_get_adapter",
    "i2c_new_dummy_device",
    "i2c_put_adapter",
    "i2c_unregister_device",
    "i2c_verify_client",
    "lock_system_sleep",
    "mutex_trylock",
    "mutex_unlock",
    "of_device_is_available",
    "of_device_is_compatible",
    "of_find_device_by_node",
    "of_find_node_opts_by_path",
    "of_find_property",
    "of_machine_compatible_match",
    "of_node_put",
    "of_property_read_variable_u32_array",
    "param_get_bool",
    "param_ops_bool",
    "put_device",
    "strcmp",
    "unlock_system_sleep",
}
# Compiler helpers only. Review new imports explicitly, including weak ones.
allowed = required | {"__stack_chk_fail", "memcpy", "memset"}
exports = {
    symbol
    for _, symbol, provider, *_ in map(str.split, symvers.read_text().splitlines())
    if provider == "vmlinux"
}
symbols = subprocess.check_output(["nm", "-u", str(module)], text=True)
imports = set()
for line in symbols.splitlines():
    kind, name = line.split()
    if kind != "U":
        raise SystemExit(f"Unexpected import binding {kind} for {name}")
    imports.add(name)
if required - imports:
    raise SystemExit("Missing observer imports: " + repr(sorted(required - imports)))
if imports - allowed:
    raise SystemExit("Unexpected observer imports: " + repr(sorted(imports - allowed)))
if imports - exports:
    raise SystemExit(
        "Missing from built-in exports: " + repr(sorted(imports - exports))
    )
print(f"NFC observer has {len(imports)} reviewed imports from the exact vmlinux")

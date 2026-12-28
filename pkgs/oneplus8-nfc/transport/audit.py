# SPDX-License-Identifier: GPL-2.0
"""Check a diagnostic module's entire undefined symbol set against built-in exports."""

import subprocess
import sys
from pathlib import Path

module, symvers = map(Path, sys.argv[1:])
header = module.read_bytes()[:20]
if header[:6] != b"\x7fELF\x02\x01" or header[16:20] != b"\x01\x00\xb7\x00":
    raise SystemExit("Expected a little-endian AArch64 relocatable object")

common = {
    "device_is_bound",
    "lock_system_sleep",
    "mutex_trylock",
    "mutex_unlock",
    "of_device_is_available",
    "of_device_is_compatible",
    "of_find_device_by_node",
    "of_find_node_opts_by_path",
    "of_machine_compatible_match",
    "of_node_put",
    "of_property_read_variable_u32_array",
    "param_get_bool",
    "param_ops_bool",
    "put_device",
    "strcmp",
    "unlock_system_sleep",
}
modules = {
    "oneplus8_nfc_observe.ko": {
        "device_for_each_child",
        "i2c_get_adapter",
        "i2c_new_dummy_device",
        "i2c_put_adapter",
        "i2c_unregister_device",
        "i2c_verify_client",
        "of_find_property",
    },
    "oneplus8_nfc_clock.ko": {
        "__clk_get_hw",
        "__clk_get_name",
        "clk_disable",
        "clk_enable",
        "clk_get_parent",
        "clk_get_rate",
        "clk_hw_is_prepared",
        "clk_prepare",
        "clk_put",
        "clk_unprepare",
        "cmd_db_read_addr",
        "cmd_db_read_slave_id",
        "msleep",
        "of_clk_get_from_provider",
    },
}
modules["oneplus8_nfc_combined.ko"] = (
    modules["oneplus8_nfc_observe.ko"] | modules["oneplus8_nfc_clock.ko"]
)
modules["oneplus8_nfc_supply.ko"] = modules["oneplus8_nfc_clock.ko"] | {
    "__module_get",
    "__of_parse_phandle_with_args",
    "__pm_runtime_idle",
    "__root_device_register",
    "of_find_property",
    "of_property_read_string",
    "of_regulator_get_optional",
    "pm_runtime_get_if_active",
    "regulator_disable",
    "regulator_enable",
    "regulator_get_voltage",
    "regulator_is_enabled",
    "regulator_put",
    "root_device_unregister",
}
if module.name not in modules:
    raise SystemExit("Unknown NFC diagnostic module")
required = common | modules[module.name]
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
    raise SystemExit("Missing diagnostic imports: " + repr(sorted(required - imports)))
if imports - allowed:
    raise SystemExit(
        "Unexpected diagnostic imports: " + repr(sorted(imports - allowed))
    )
if imports - exports:
    raise SystemExit(
        "Missing from built-in exports: " + repr(sorted(imports - exports))
    )
print(f"{module.name} has {len(imports)} reviewed imports from the exact vmlinux")

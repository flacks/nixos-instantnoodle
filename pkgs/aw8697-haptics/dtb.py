"""Add the qualified OnePlus 8 haptic wiring to its selected kernel DTB.

This preserves the kernel build and every unrelated DT property. The guarded
pin correction is shared with the diagnostic that physically qualified it.
Actuator properties are provisional until an upstream binding is accepted.
"""
import argparse
from pathlib import Path
import struct
import subprocess

from prepare import BUSES, HAPTICS_BUS, TLMM, fdt_properties, haptics_changes, require

NODE = HAPTICS_BUS + "/haptics@5a"
SLIDER_BUS = BUSES[0]
SLIDER_NODE = SLIDER_BUS + "/alert-slider@18"
SLIDER_SUPPLY = "/soc@0/rsc@18200000/regulators-1/ldo10"


def prepare_haptics(source, output, slider=False):
    old = fdt_properties(source.read_bytes())
    require(b"oneplus,instantnoodle" in old.get(("/", "compatible"), b"").split(b"\0"),
            "Expected exact OnePlus 8 compatible")
    removed = haptics_changes(old)
    require(old.get((HAPTICS_BUS, "#address-cells")) == struct.pack(">I", 1)
            and old.get((HAPTICS_BUS, "#size-cells")) == bytes(4),
            "Unexpected haptics bus addressing")
    require(not any(node == NODE or node.startswith(NODE + "/") for node, _ in old),
            "Haptics node already exists")
    require(not any(node.startswith(HAPTICS_BUS + "/") and name == "reg"
                    and value == struct.pack(">I", 0x5a)
                    for (node, name), value in old.items()), "Address 0x5a already occupied")
    if slider:
        require(old.get((SLIDER_BUS, "status")) == b"disabled\0",
                "Slider bus is not disabled")
        require(old.get((SLIDER_BUS, "#address-cells")) == struct.pack(">I", 1)
                and old.get((SLIDER_BUS, "#size-cells")) == bytes(4),
                "Unexpected slider bus addressing")
        require(not any(node == SLIDER_NODE or node.startswith(SLIDER_NODE + "/")
                        for node, _ in old), "Slider node already exists")
        for address in (0x18, 0x19):
            require(not any(node.startswith(SLIDER_BUS + "/") and name == "reg"
                            and value == struct.pack(">I", address)
                            for (node, name), value in old.items()),
                    f"Slider address 0x{address:02x} already occupied")
        require(old.get(("/soc@0/rsc@18200000/regulators-1", "compatible"))
                == b"qcom,pm8150l-rpmh-regulators\0",
                "Unexpected OnePlus 8 slider supply controller")
        require(old.get((SLIDER_SUPPLY, "regulator-name")) == b"vreg_l10c_3p0\0"
                and old.get((SLIDER_SUPPLY, "regulator-min-microvolt"))
                == struct.pack(">I", 3000000)
                and old.get((SLIDER_SUPPLY, "regulator-max-microvolt"))
                == struct.pack(">I", 3312000),
                "Unexpected OnePlus 8 slider supply")
        require((SLIDER_SUPPLY, "phandle") not in old
                and (SLIDER_SUPPLY, "linux,phandle") not in old,
                "Slider supply already has a phandle")
        handles = [struct.unpack(">I", value)[0]
                   for (node, name), value in old.items()
                   if name in ("phandle", "linux,phandle") and len(value) == 4]
        supply_phandle = max(handles, default=0) + 1
        require(supply_phandle < 0xffffffff, "No free slider supply phandle")
    properties = {
        "compatible": b"awinic,aw8697\0",
        "reg": struct.pack(">I", 0x5a),
        "reset-gpios": old[(TLMM, "phandle")] + struct.pack(">II", 72, 1),
        "awinic,resonance-frequency-hz": struct.pack(">I", 170),
        "awinic,drive-level": struct.pack(">I", 54),
        "awinic,overdrive-level": struct.pack(">I", 54),
    }
    slider_properties = {}
    if slider:
        slider_properties = {
            "compatible": b"oneplus,ist8801-alert-slider\0",
            "reg": struct.pack(">I", 0x18),
            "oneplus,up-address": struct.pack(">I", 0x19),
            "vdd-supply": struct.pack(">I", supply_phandle),
        }
    with output.open("xb") as stream:
        stream.write(source.read_bytes())
    for node, name in sorted(removed):
        subprocess.run(["fdtput", "-d", str(output), node, name], check=True)
    subprocess.run(["fdtput", "-t", "s", str(output), HAPTICS_BUS, "status", "okay"], check=True)
    subprocess.run(["fdtput", "-c", str(output), NODE], check=True)
    for name, value in properties.items():
        if name == "compatible":
            args = ["s", value[:-1].decode("ascii")]
        else:
            args = ["x", *[f"{n:x}" for n in struct.unpack(">" + "I" * (len(value) // 4), value)]]
        subprocess.run(["fdtput", "-t", args[0], str(output), NODE, name, *args[1:]], check=True)
    if slider:
        subprocess.run(["fdtput", "-t", "x", str(output), SLIDER_SUPPLY,
                        "phandle", f"{supply_phandle:x}"], check=True)
        subprocess.run(["fdtput", "-t", "s", str(output), SLIDER_BUS, "status", "okay"],
                       check=True)
        subprocess.run(["fdtput", "-c", str(output), SLIDER_NODE], check=True)
        for name, value in slider_properties.items():
            if name == "compatible":
                args = ["s", value[:-1].decode("ascii")]
            else:
                args = ["x", f"{struct.unpack('>I', value)[0]:x}"]
            subprocess.run(["fdtput", "-t", args[0], str(output), SLIDER_NODE,
                            name, *args[1:]], check=True)
    expected = {key: value for key, value in old.items() if key not in removed}
    expected[(HAPTICS_BUS, "status")] = b"okay\0"
    expected.update({(NODE, name): value for name, value in properties.items()})
    if slider:
        expected[(SLIDER_SUPPLY, "phandle")] = struct.pack(">I", supply_phandle)
        expected[(SLIDER_BUS, "status")] = b"okay\0"
        expected.update({(SLIDER_NODE, name): value
                         for name, value in slider_properties.items()})
    require(fdt_properties(output.read_bytes()) == expected, "Unexpected device-tree changes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--slider", action="store_true",
                        help="Enable the OnePlus 8 IST8801 pair and alert slider input driver")
    args = parser.parse_args()
    prepare_haptics(args.source, args.output, slider=args.slider)

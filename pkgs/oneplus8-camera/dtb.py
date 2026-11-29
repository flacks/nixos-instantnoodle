"""Add OnePlus 8 camera topology, optionally including the rear ID probe."""

import argparse
import struct
import subprocess
import tempfile
from pathlib import Path

from prepare import fdt_properties, require

CCI = "/soc@0/cci@ac50000"
CAMSS = "/soc@0/camss@ac6a000"
TLMM = "/soc@0/pinctrl@f100000"
CAMCC = "/soc@0/clock-controller@ad00000"
SENSOR = CCI + "/i2c-bus@0/camera@10"
REGULATORS = "/soc@0/rsc@18200000"
REAR_CCI = "/soc@0/cci@ac4f000"
REAR_SENSOR = REAR_CCI + "/i2c-bus@0/camera@1a"
REAR_LENS = REAR_CCI + "/i2c-bus@0/lens@72"
FLASH_LED = "/soc@0/spmi@c440000/pmic@5/led-controller@d300/led-0"
REAR_SUPPLIES = {
    "REAR_VANA": (REGULATORS + "/regulators-0/smps5", "vreg_s5a_1p9"),
    "REAR_VDIG": (REGULATORS + "/regulators-2/ldo1", "vreg_l1f_1p1"),
    "REAR_VDIG2": (REGULATORS + "/regulators-2/ldo2", "vreg_l2f_1p2"),
    "REAR_VAF": (REGULATORS + "/regulators-2/ldo5", "vreg_l5f_2p8"),
}
SUPPLIES = {
    "BOB": (REGULATORS + "/regulators-1/bob", "vreg_bob"),
    "VDIG": (REGULATORS + "/regulators-2/ldo3", "vreg_l3f_1p05"),
    "VIO": (REGULATORS + "/regulators-2/ldo7", "vreg_l7f_1p8"),
    "PHY": (REGULATORS + "/regulators-0/ldo5", "vreg_l5a_0p88"),
    "PLL": (REGULATORS + "/regulators-0/ldo9", "vreg_l9a_1p2"),
}


def u32(value):
    return struct.pack(">I", value)


def prepare_camera(
    source,
    output,
    *,
    rear_probe=False,
    rear_stream=False,
    rear_focus=False,
    rear_flash=False,
    ultrawide_probe=False,
    ultrawide_stream=False,
    macro_probe=False,
):
    require(
        not (rear_probe and rear_stream), "Rear probe and stream are mutually exclusive"
    )
    require(not rear_focus or rear_stream, "Rear focus requires rear streaming")
    require(not rear_flash or rear_stream, "Rear flash requires rear streaming")
    require(
        not (ultrawide_probe and ultrawide_stream),
        "Ultrawide probe and stream are mutually exclusive",
    )
    raw = source.read_bytes()
    old = fdt_properties(raw)
    require(
        b"oneplus,instantnoodle" in old.get(("/", "compatible"), b"").split(b"\0"),
        "Expected exact OnePlus 8 compatible",
    )
    for node in (CCI, CAMSS):
        require(
            old.get((node, "status")) == b"disabled\0",
            "Camera controller already enabled",
        )
    require(
        old.get((CCI + "/i2c-bus@0", "#address-cells")) == u32(1)
        and old.get((CCI + "/i2c-bus@0", "#size-cells")) == u32(0),
        "Unexpected CCI bus addressing",
    )
    require(
        not any(node.startswith(CCI + "/i2c-bus@0/") for node, _ in old),
        "Front camera bus already has children",
    )
    new_roots = (
        "/regulator-camera-front-vana",
        SENSOR,
        TLMM + "/camera-front-default-state",
        TLMM + "/camera-front-vana-default-state",
        CAMSS + "/ports/port@2/endpoint",
    )
    supplies = dict(SUPPLIES)
    replacements = {}
    uw_pmic = "/soc@0/spmi@c440000/pmic@a/gpio@c000"
    if ultrawide_probe or ultrawide_stream:
        bus = CCI + "/i2c-bus@1"
        require(
            old.get((bus, "reg")) == u32(1)
            and old.get((bus, "#address-cells")) == u32(1)
            and old.get((bus, "#size-cells")) == u32(0),
            "Unexpected ultrawide CCI bus",
        )
        require(
            not any(n.startswith(bus + "/") for n, _ in old),
            "Ultrawide bus already in use",
        )
        require(
            old.get((uw_pmic, "#gpio-cells")) == u32(2)
            and b"qcom,spmi-gpio" in old.get((uw_pmic, "compatible"), b"").split(b"\0"),
            "Unexpected PM8009 GPIO controller",
        )
        supplies["UW_VDIG"] = (REGULATORS + "/regulators-2/ldo4", "vreg_l4f_1p05")
        for token, low, high in (
            ("UW_VDIG", 1056000, 1056000),
            ("BOB", 3008000, 3960000),
        ):
            node = supplies[token][0]
            require(
                old.get((node, "regulator-min-microvolt")) == u32(low)
                and old.get((node, "regulator-max-microvolt")) == u32(high),
                "Unexpected ultrawide supply voltage",
            )
        new_roots += (
            bus + "/camera@1a",
            TLMM + "/camera-ultrawide-default-state",
            uw_pmic + "/camera-ultrawide-vana-state",
        )

    if ultrawide_stream:
        port = CAMSS + "/ports/port@3"
        require(old.get((port, "reg")) == u32(3), "Unexpected ultrawide CSIPHY port")
        new_roots += (port + "/endpoint",)
    if rear_probe or rear_stream or macro_probe:
        require(
            old.get((REAR_CCI, "status")) == b"disabled\0",
            "Rear CCI already enabled",
        )
        replacements[(REAR_CCI, "status")] = b"okay\0"
    if macro_probe:
        bus = REAR_CCI + "/i2c-bus@1"
        require(
            old.get((bus, "reg")) == u32(1)
            and old.get((bus, "#address-cells")) == u32(1)
            and old.get((bus, "#size-cells")) == u32(0)
            and not any(node.startswith(bus + "/") for node, _ in old),
            "Unexpected macro CCI bus",
        )
        bob = SUPPLIES["BOB"][0]
        require(
            old.get((bob, "regulator-min-microvolt")) == u32(3008000)
            and old.get((bob, "regulator-max-microvolt")) == u32(3960000),
            "Unexpected macro analog supply voltage",
        )
        new_roots += (bus + "/camera@17", TLMM + "/camera-macro-default-state")
    if rear_probe or rear_stream:
        require(
            not any(node.startswith(REAR_CCI + "/i2c-bus@0/") for node, _ in old),
            "Rear camera bus already has children",
        )
        supplies.update(REAR_SUPPLIES)
        new_roots += (REAR_SENSOR, TLMM + "/camera-rear-probe-default-state")
        if rear_stream:
            new_roots += (CAMSS + "/ports/port@0/endpoint",)
        if rear_focus:
            new_roots += (REAR_LENS,)
        for token, low, high in (
            ("REAR_VANA", 1824000, 2040000),
            ("REAR_VDIG", 1104000, 1104000),
            ("REAR_VDIG2", 1200000, 1200000),
            ("REAR_VAF", 2800000, 3000000),
            ("BOB", 3008000, 3960000),
        ):
            node = supplies[token][0]
            require(
                old.get((node, "regulator-min-microvolt")) == u32(low)
                and old.get((node, "regulator-max-microvolt")) == u32(high),
                "Unexpected rear camera supply voltage",
            )
        # Stock requests nominal 1.1 V; the mainline PM8009 NLDO selector
        # rounds up to 1.104 V (320 mV + 98 * 8 mV). It has no consumers
        # in the selected mainline tree; reject silently changing another user.
        node = supplies["REAR_VDIG2"][0]
        handle = old.get((node, "phandle"))
        require(
            handle is None
            or not any(
                key.endswith("-supply") and value == handle
                for (_, key), value in old.items()
            ),
            "Rear auxiliary digital supply already has a consumer",
        )
        for key in ("regulator-min-microvolt", "regulator-max-microvolt"):
            replacements[(node, key)] = u32(1104000)
        replacements[(node, "regulator-name")] = b"vreg_l2f_1p1\0"
    require(
        not any(
            node == root or node.startswith(root + "/")
            for node, _ in old
            for root in new_roots
        ),
        "Front camera topology already exists",
    )
    handles = [
        int.from_bytes(value, "big")
        for (node, key), value in old.items()
        if key == "phandle"
    ]
    next_handle = max(handles) + 1
    require(next_handle + len(supplies) < 0xFFFFFFFF, "No free phandle range")
    tokens = {}
    targets = {"TLMM": TLMM, "CAMCC": CAMCC}
    additions = {}
    if ultrawide_probe or ultrawide_stream:
        targets["UW_PMIC"] = uw_pmic
    for token, node in targets.items():
        require((node, "phandle") in old, "Missing controller phandle")
        tokens[token] = int.from_bytes(old[(node, "phandle")], "big")
    if rear_flash:
        require(
            old.get((FLASH_LED, "led-sources")) == u32(1)
            and old.get((FLASH_LED, "led-max-microamp")) == u32(300000)
            and old.get((FLASH_LED, "flash-max-microamp")) == u32(1000000)
            and old.get((FLASH_LED, "flash-max-timeout-us")) == u32(1280000),
            "Unexpected rear flash channel or limits",
        )
        targets["FLASH"] = FLASH_LED
        if (FLASH_LED, "phandle") in old:
            tokens["FLASH"] = int.from_bytes(old[(FLASH_LED, "phandle")], "big")
        else:
            tokens["FLASH"] = next_handle
            additions[(FLASH_LED, "phandle")] = u32(next_handle)
            next_handle += 1
    for token, (node, name) in supplies.items():
        targets[token] = node
        require(
            old.get((node, "regulator-name")) == name.encode() + b"\0",
            "Unexpected camera supply",
        )
        if (node, "phandle") in old:
            tokens[token] = int.from_bytes(old[(node, "phandle")], "big")
        else:
            tokens[token] = next_handle
            additions[(node, "phandle")] = u32(next_handle)
            next_handle += 1
    for token, voltage in (
        ("VDIG", 1056000),
        ("VIO", 1800000),
        ("PHY", 880000),
        ("PLL", 1200000),
    ):
        node = SUPPLIES[token][0]
        require(
            old.get((node, "regulator-min-microvolt")) == u32(voltage)
            and old.get((node, "regulator-max-microvolt")) == u32(voltage),
            "Unexpected camera supply voltage",
        )

    with tempfile.TemporaryDirectory(prefix="oneplus8-camera-dtb-") as temp:
        temp = Path(temp)
        base = temp / "base.dtb"
        base.write_bytes(raw)
        for (node, key), value in additions.items():
            subprocess.run(
                ["fdtput", "-t", "x", str(base), node, key, value.hex()], check=True
            )
        for (node, key), value in replacements.items():
            if key in ("status", "regulator-name"):
                kind, text = "s", value.rstrip(b"\0").decode()
            else:
                kind, text = "x", value.hex()
            subprocess.run(
                ["fdtput", "-t", kind, str(base), node, key, text], check=True
            )
        if not any(node == "/__symbols__" for node, _ in old):
            subprocess.run(["fdtput", "-c", str(base), "/__symbols__"], check=True)
        for token, target in targets.items():
            symbol = "camera_base_" + token.lower()
            require(
                ("/__symbols__", symbol) not in old, "Camera base symbol already exists"
            )
            subprocess.run(
                ["fdtput", "-t", "s", str(base), "/__symbols__", symbol, target],
                check=True,
            )
        dts = Path(__file__).with_name("front.dts")
        overlay = temp / "front.dtbo"
        subprocess.run(
            ["dtc", "-@", "-I", "dts", "-O", "dtb", "-o", str(overlay), str(dts)],
            check=True,
        )
        merged = temp / "merged.dtb"
        subprocess.run(
            ["fdtoverlay", "-i", str(base), "-o", str(merged), str(overlay)], check=True
        )
        if rear_probe or rear_stream:
            rear_overlay = temp / "rear.dtbo"
            subprocess.run(
                [
                    "dtc",
                    "-@",
                    "-I",
                    "dts",
                    "-O",
                    "dtb",
                    "-o",
                    str(rear_overlay),
                    str(Path(__file__).with_name("rear-probe.dts")),
                ],
                check=True,
            )
            rear_merged = temp / "rear.dtb"
            subprocess.run(
                [
                    "fdtoverlay",
                    "-i",
                    str(merged),
                    "-o",
                    str(rear_merged),
                    str(rear_overlay),
                ],
                check=True,
            )
            merged = rear_merged
        if rear_stream:
            overlay = temp / "rear-stream.dtbo"
            subprocess.run(
                [
                    "dtc",
                    "-@",
                    "-I",
                    "dts",
                    "-O",
                    "dtb",
                    "-o",
                    str(overlay),
                    str(Path(__file__).with_name("rear-stream.dts")),
                ],
                check=True,
            )
            rear_stream_merged = temp / "rear-stream.dtb"
            subprocess.run(
                [
                    "fdtoverlay",
                    "-i",
                    str(merged),
                    "-o",
                    str(rear_stream_merged),
                    str(overlay),
                ],
                check=True,
            )
            merged = rear_stream_merged
        if rear_focus:
            overlay = temp / "rear-focus.dtbo"
            subprocess.run(
                [
                    "dtc",
                    "-@",
                    "-I",
                    "dts",
                    "-O",
                    "dtb",
                    "-o",
                    str(overlay),
                    str(Path(__file__).with_name("rear-focus.dts")),
                ],
                check=True,
            )
            focused = temp / "rear-focus.dtb"
            subprocess.run(
                ["fdtoverlay", "-i", str(merged), "-o", str(focused), str(overlay)],
                check=True,
            )
            merged = focused
        if rear_flash:
            overlay = temp / "rear-flash.dtbo"
            subprocess.run(
                [
                    "dtc",
                    "-@",
                    "-I",
                    "dts",
                    "-O",
                    "dtb",
                    "-o",
                    str(overlay),
                    str(Path(__file__).with_name("rear-flash.dts")),
                ],
                check=True,
            )
            flashed = temp / "rear-flash.dtb"
            subprocess.run(
                ["fdtoverlay", "-i", str(merged), "-o", str(flashed), str(overlay)],
                check=True,
            )
            merged = flashed
        for name, enabled in (
            ("ultrawide-probe", ultrawide_probe or ultrawide_stream),
            ("ultrawide-stream", ultrawide_stream),
            ("macro-probe", macro_probe),
        ):
            if not enabled:
                continue
            overlay = temp / f"{name}.dtbo"
            subprocess.run(
                [
                    "dtc",
                    "-@",
                    "-I",
                    "dts",
                    "-O",
                    "dtb",
                    "-o",
                    str(overlay),
                    str(Path(__file__).with_name(f"{name}.dts")),
                ],
                check=True,
            )
            probed = temp / f"{name}.dtb"
            subprocess.run(
                ["fdtoverlay", "-i", str(merged), "-o", str(probed), str(overlay)],
                check=True,
            )
            merged = probed
        for token in targets:
            subprocess.run(
                [
                    "fdtput",
                    "-d",
                    str(merged),
                    "/__symbols__",
                    "camera_base_" + token.lower(),
                ],
                check=True,
            )
        result = merged.read_bytes()
    new = fdt_properties(result)
    changes = {(CCI, "status"): b"okay\0", (CAMSS, "status"): b"okay\0"}
    changes.update(additions)
    changes.update(replacements)
    changes[(CAMSS, "vdda-phy-supply")] = u32(tokens["PHY"])
    changes[(CAMSS, "vdda-pll-supply")] = u32(tokens["PLL"])
    for key, value in old.items():
        require(
            new.get(key) == changes.get(key, value),
            "Unrelated DT property changed: " + str(key),
        )
    for key in new.keys() - old.keys() - changes.keys():
        node, name = key
        require(
            node == "/__symbols__"
            or any(node == root or node.startswith(root + "/") for root in new_roots),
            "Unexpected new DT property: " + str(key),
        )
    for key, value in changes.items():
        require(new.get(key) == value, "Camera topology change missing")
    endpoints = [(SENSOR, 2)]
    if rear_stream:
        endpoints.append((REAR_SENSOR, 0))
    if ultrawide_stream:
        endpoints.append((CCI + "/i2c-bus@1/camera@1a", 3))
    for sensor, port in endpoints:
        source_ep = sensor + "/port/endpoint"
        sink_ep = CAMSS + f"/ports/port@{port}/endpoint"
        require(
            new[(source_ep, "remote-endpoint")] == new[(sink_ep, "phandle")]
            and new[(sink_ep, "remote-endpoint")] == new[(source_ep, "phandle")],
            f"Camera endpoint links are not reciprocal on CSIPHY{port}",
        )
    with output.open("xb") as stream:
        stream.write(result)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path)
    parser.add_argument("output", type=Path)
    rear = parser.add_mutually_exclusive_group()
    rear.add_argument("--rear-probe", action="store_true")
    rear.add_argument("--rear-stream", action="store_true")
    parser.add_argument("--rear-focus", action="store_true")
    parser.add_argument("--rear-flash", action="store_true")
    ultrawide = parser.add_mutually_exclusive_group()
    ultrawide.add_argument("--ultrawide-probe", action="store_true")
    ultrawide.add_argument("--ultrawide-stream", action="store_true")
    parser.add_argument("--macro-probe", action="store_true")
    args = parser.parse_args()
    prepare_camera(
        args.source,
        args.output,
        rear_probe=args.rear_probe,
        rear_stream=args.rear_stream,
        rear_focus=args.rear_focus,
        rear_flash=args.rear_flash,
        ultrawide_probe=args.ultrawide_probe,
        ultrawide_stream=args.ultrawide_stream,
        macro_probe=args.macro_probe,
    )

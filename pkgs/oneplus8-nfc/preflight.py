"""Check a saved OnePlus 8 Linux boot image for the pre-NFC wiring baseline."""

import argparse
import struct
from pathlib import Path

from prepare import (
    BUSES,
    PARTITION_SIZE,
    TLMM,
    fdt_properties,
    parse_boot,
    require,
    sha,
)

BUS = BUSES[0]
SLIDER = BUS + "/alert-slider@18"
SUPPLY = "/soc@0/rsc@18200000/regulators-1/ldo10"
I2C_STATE = TLMM + "/qup-i2c1-default-state"
RSC = "/soc@0/rsc@18200000"
RPMH = RSC + "/clock-controller"
XO = "/clocks/xo-board"
BB3 = {4, 5}  # Linux SM8250 RPMH_LN_BB_CLK3 and RPMH_LN_BB_CLK3_A
NFC_PINS = {7, 83, 110, 111}
# These vendor GPIO lists lack the standard -gpios suffix. Check even
# when a consumer is registered outside the expected I²C controller.
NQ_GPIOS = {"qcom,nq-" + k for k in ("ven", "esepwr", "firm", "irq", "clkreq")}


def cells(raw):
    require(len(raw) % 4 == 0, "Malformed device tree cells")
    return struct.unpack(f">{len(raw) // 4}I", raw)


def ancestors(node):
    while node != "/":
        yield node
        node = node.rsplit("/", 1)[0] or "/"
    yield "/"


def enabled(tree, node):
    return all(
        tree.get((path, "status"), b"okay\0") in (b"okay\0", b"ok\0")
        for path in ancestors(node)
    )


def check_consumers(tree):
    # A pin definition by itself does not claim a line. Follow every state
    # of enabled consumers, including grouped subnodes and sleep states.
    owners = {}
    states = set()
    names = {f"gpio{pin}".encode() for pin in NFC_PINS}
    for (node, key), value in tree.items():
        if key == "linux,phandle":
            require(tree.get((node, "phandle")) == value, "Unexpected legacy handle")
        if key == "phandle":
            require(
                len(value) == 4 and value not in (bytes(4), b"\xff" * 4),
                "Invalid handle",
            )
            handle = cells(value)[0]
            require(handle not in owners, "Ambiguous handle")
            owners[handle] = node
        if (
            key in ("pins", "groups")
            and node.startswith(TLMM + "/")
            and names.intersection(value.split(b"\0"))
        ):
            states.update(ancestors(node))

    for (node, key), value in tree.items():
        if not enabled(tree, node):
            continue
        if key.startswith("pinctrl-") and key[8:].isdigit():
            for handle in cells(value):
                require(
                    handle in owners and owners[handle] not in states,
                    "Conflicting pinctrl state",
                )
        elif key == "gpio-reserved-ranges" and node == TLMM:
            ranges = cells(value)
            require(len(ranges) % 2 == 0, "Malformed reserved ranges")
            for first, count in zip(ranges[::2], ranges[1::2]):
                require(
                    all(pin not in range(first, first + count) for pin in NFC_PINS),
                    "Reserved NFC pin",
                )
        elif key in ("clocks", "assigned-clocks", "assigned-clock-parents"):
            check_references(tree, owners, value, "#clock-cells", key != "clocks")
        elif key == "protected-clocks" and node == RPMH:
            require(BB3.isdisjoint(cells(value)), "BB3 protected by firmware")
        elif key == "interrupts":
            parent = next(
                (
                    tree[path, "interrupt-parent"]
                    for path in ancestors(node)
                    if (path, "interrupt-parent") in tree
                ),
                None,
            )
            if parent == tree[TLMM, "phandle"]:
                check_local_pins(value)
        elif key == "interrupts-extended":
            check_references(tree, owners, value, "#interrupt-cells")
        elif key in NQ_GPIOS:
            check_references(tree, owners, value, "#gpio-cells")
        elif key in ("gpios", "gpio") or key.endswith(("-gpios", "-gpio")):
            if (node, "gpio-hog") in tree:
                if node.rsplit("/", 1)[0] == TLMM:
                    check_local_pins(value)
            else:
                check_references(tree, owners, value, "#gpio-cells")


def check_local_pins(value):
    pins = cells(value)
    require(len(pins) % 2 == 0, "Malformed TLMM pin list")
    require(NFC_PINS.isdisjoint(pins[::2]), "TLMM pin already claimed")


def check_references(tree, owners, value, count_key, allow_skip=False):
    # IDs are local to the provider. Fixed clocks take no arguments and
    # assigned clock lists can have a null entry before a later reference.
    data = cells(value)
    pos = 0
    while pos < len(data):
        if allow_skip and data[pos] == 0:
            pos += 1
            continue
        provider = owners.get(data[pos])
        size = cells(tree.get((provider, count_key), b""))
        require(
            len(size) == 1 and size[0] < len(data) - pos,
            f"Invalid reference for {count_key}",
        )
        if count_key == "#clock-cells":
            if provider == RPMH:
                require(data[pos + 1] not in BB3, "BB3 already referenced")
        else:
            require(size[0] > 0, "Invalid pin reference")
            if provider == TLMM:
                require(data[pos + 1] not in NFC_PINS, "TLMM pin already claimed")
        pos += 1 + size[0]


def check_tree(tree):
    def expect(node, key, expected):
        require(tree.get((node, key)) == expected, f"Unexpected {key} on {node}")

    expect("/", "compatible", b"oneplus,instantnoodle\0qcom,kona\0qcom,sm8250\0")
    expect("/aliases", "i2c1", BUS.encode() + b"\0")
    for node in (SLIDER, SUPPLY, TLMM, I2C_STATE, RPMH, XO):
        require(enabled(tree, node), f"Disabled {node} or parent")
    for node in (I2C_STATE, SUPPLY, TLMM, RPMH, XO):
        require((node, "phandle") in tree, f"Missing handle on {node}")
    expect(BUS.rsplit("/", 1)[0], "compatible", b"qcom,geni-se-qup\0")
    expect(BUS, "compatible", b"qcom,geni-i2c\0")
    expect(BUS, "reg", struct.pack(">QQ", 0x984000, 0x4000))
    expect(BUS, "#address-cells", struct.pack(">I", 1))
    expect(BUS, "#size-cells", bytes(4))
    for key in ("clock-frequency", "qcom,clk-freq-out"):
        require((BUS, key) not in tree, f"Changed I2C clock policy via {key}")
    expect(BUS, "pinctrl-names", b"default\0")
    expect(BUS, "pinctrl-0", tree[I2C_STATE, "phandle"])
    expect(I2C_STATE, "pins", b"gpio4\0gpio5\0")
    expect(I2C_STATE, "function", b"qup1\0")
    expect(I2C_STATE, "drive-strength", struct.pack(">I", 2))
    expect(I2C_STATE, "bias-disable", b"")
    expect(TLMM, "compatible", b"qcom,sm8250-pinctrl\0")
    for key in ("#gpio-cells", "#interrupt-cells"):
        expect(TLMM, key, struct.pack(">I", 2))
    for key in ("gpio-controller", "interrupt-controller"):
        expect(TLMM, key, b"")
    # Reject even a disabled extra client. The second slider address has no
    # separate DT child and must remain reserved.
    children = {node for node, _ in tree if node.startswith(BUS + "/")}
    require(children == {SLIDER}, "Unexpected shared bus client")
    expect(SLIDER, "compatible", b"oneplus,ist8801-alert-slider\0")
    expect(SLIDER, "reg", struct.pack(">I", 0x18))
    expect(SLIDER, "oneplus,up-address", struct.pack(">I", 0x19))
    expect(SLIDER, "vdd-supply", tree[SUPPLY, "phandle"])
    expect(SUPPLY, "regulator-name", b"vreg_l10c_3p0\0")
    expect(SUPPLY, "regulator-min-microvolt", struct.pack(">I", 3000000))
    expect(SUPPLY, "regulator-max-microvolt", struct.pack(">I", 3312000))
    expect(RSC, "compatible", b"qcom,rpmh-rsc\0")
    expect(RPMH, "compatible", b"qcom,sm8250-rpmh-clk\0")
    expect(RPMH, "#clock-cells", struct.pack(">I", 1))
    expect(RPMH, "clocks", tree[XO, "phandle"])
    expect(RPMH, "clock-names", b"xo\0")
    expect(XO, "compatible", b"fixed-clock\0")
    expect(XO, "#clock-cells", struct.pack(">I", 0))
    expect(XO, "clock-frequency", struct.pack(">I", 38400000))
    expect(XO, "clock-output-names", b"xo_board\0")
    check_consumers(tree)


def check_image(image, expected_sha256):
    require(sha(image) == expected_sha256, "Image digest mismatch")
    _, parts = parse_boot(image)
    check_tree(fdt_properties(parts[-1]))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("image", type=Path)
    parser.add_argument("--sha256", required=True, help="Expected full image SHA-256")
    args = parser.parse_args()
    try:
        require(args.image.is_file(), "Expected a regular boot image file")
        require(args.image.stat().st_size <= PARTITION_SIZE, "Boot image too large")
        check_image(args.image.read_bytes(), args.sha256)
    except (ValueError, OSError) as error:
        parser.error(str(error))
    print(
        "Static OnePlus 8 baseline passed. No NFC controller or runtime state tested."
    )

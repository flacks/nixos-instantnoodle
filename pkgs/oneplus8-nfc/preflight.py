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
# Populated entries in Linux 7.3.7 sm8250_rpmh_clocks, not the entire
# binding header. The OxygenOS Kona provider has a different numbering.
SM8250_CLOCKS = {0, 1, 2, 3, 4, 5, 6, 7, 10, 11, 12, 13, 14}
CLOCK_LISTS = {"clocks", "assigned-clocks", "assigned-clock-parents"}
SPMI = "/soc@0/spmi@c440000"
PM8150 = SPMI + "/pmic@0"
PM_GPIO = PM8150 + "/gpio@c000"
S4A = "/regulator-vreg-s4a-1p8"
S5A = RSC + "/regulators-0/smps5"
L12A = RSC + "/regulators-0/ldo12"
UFS = "/soc@0/ufshc@1d84000"
USB_PHY = "/soc@0/phy@88e3000"
# Keep the separate secure-element SPI pins reserved. They are never
# candidates for observation or control through the NFC I²C transport.
ESE_SPI = {28, 29, 30, 31}
NFC_PINS = {TLMM: {7, 83, 110, 111}, PM_GPIO: {3}}
WATCHED_PINS = {**NFC_PINS, TLMM: NFC_PINS[TLMM] | ESE_SPI}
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


def interrupt_parent(tree, owners, node):
    # An implicit parent with #interrupt-cells (e.g. SPMI) takes precedence
    # over a more distant interrupt-parent, even without its own phandle.
    seen = set()
    while node:
        require(node not in seen, "Circular interrupt parent")
        seen.add(node)
        parent = tree.get((node, "interrupt-parent"))
        if parent is None:
            if node == "/":
                return None
            node = node.rsplit("/", 1)[0] or "/"
        else:
            require(len(parent) == 4, "Invalid interrupt parent")
            node = owners.get(cells(parent)[0])
            require(node is not None, "Unknown interrupt parent")
        if (node, "#interrupt-cells") in tree:
            return node


def phandles(tree):
    owners = {}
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
    return owners


def rpmh_references(tree, owners, rpmh, supported):
    """Yield enabled consumers' RPMh references, including firmware reservations."""
    for (node, key), value in tree.items():
        if key == "compatible":
            if node != rpmh and enabled(tree, node):
                require(
                    not any(c.endswith(b"-rpmh-clk") for c in value.split(b"\0")),
                    "Unexpected second RPMh clock provider",
                )
        elif key == "protected-clocks" and node == rpmh:
            for index in cells(value):
                require(index in supported, "Unsupported protected RPMh clock")
                yield node, key, index
        elif key in CLOCK_LISTS and enabled(tree, node):
            for provider, args in references(
                tree, owners, value, "#clock-cells", key != "clocks"
            ):
                if provider == rpmh:
                    require(
                        len(args) == 1 and args[0] in supported,
                        "Unsupported RPMh clock",
                    )
                    yield node, key, args[0]


def check_consumers(tree):
    owners = phandles(tree)
    for _, key, index in rpmh_references(tree, owners, RPMH, SM8250_CLOCKS):
        require(index not in BB3, f"BB3 already referenced in {key}")

    # A pin definition by itself does not claim a line. Follow every state
    # of enabled consumers, including grouped subnodes and sleep states.
    states = set()
    names = {
        provider: {f"gpio{pin}".encode() for pin in pins}
        for provider, pins in WATCHED_PINS.items()
    }
    for (node, key), value in tree.items():
        if key in ("pins", "groups"):
            for provider, pins in names.items():
                if node.startswith(provider + "/") and pins.intersection(
                    value.split(b"\0")
                ):
                    states.update(ancestors(node))

    require(
        interrupt_parent(tree, owners, PM_GPIO) == SPMI,
        "Unexpected PM8150 interrupt parent",
    )
    missing = ESE_SPI.copy()
    for (node, key), value in tree.items():
        if not enabled(tree, node):
            continue
        if key.startswith("pinctrl-") and key[8:].isdigit():
            for handle in cells(value):
                require(
                    handle in owners and owners[handle] not in states,
                    "Conflicting pinctrl state",
                )
        elif key == "gpio-reserved-ranges" and node in NFC_PINS:
            ranges = cells(value)
            require(len(ranges) % 2 == 0, "Malformed reserved ranges")
            # PMIC pin specifiers start at one, reserved offsets at zero.
            base, limit = (1, 10) if node == PM_GPIO else (0, 181)
            for first, count in zip(ranges[::2], ranges[1::2]):
                require(count and first + count <= limit, "Invalid GPIO reservation")
                reserved = range(first, first + count)
                if node == TLMM:
                    missing = {pin for pin in missing if pin not in reserved}
                require(
                    all(pin - base not in reserved for pin in NFC_PINS[node]),
                    "Reserved NFC pin",
                )
        elif key == "interrupts":
            parent = interrupt_parent(tree, owners, node)
            if parent in NFC_PINS or parent == SPMI:
                check_local_pins(parent, value)
        elif key == "interrupts-extended":
            check_references(tree, owners, value, "#interrupt-cells")
        elif key in NQ_GPIOS:
            check_references(tree, owners, value, "#gpio-cells")
        elif key in ("gpios", "gpio") or key.endswith(("-gpios", "-gpio")):
            if (node, "gpio-hog") in tree:
                parent = node.rsplit("/", 1)[0]
                if parent in NFC_PINS:
                    check_local_pins(parent, value)
            else:
                check_references(tree, owners, value, "#gpio-cells")
    require(not missing, "Missing secure-element SPI pin reservation")


def check_pin(provider, args):
    if provider == SPMI:
        # PM8150 SID 0, peripheral 0xc000 >> 8 plus GPIO3's offset 2.
        require(args[:2] != (0, 0xC2), "PM8150 GPIO3 interrupt already claimed")
    elif provider in NFC_PINS:
        require(
            args[0] not in WATCHED_PINS[provider], f"Pin already claimed on {provider}"
        )


def check_local_pins(provider, value):
    pins = cells(value)
    width = 4 if provider == SPMI else 2
    require(len(pins) % width == 0, "Malformed pin list")
    for i in range(0, len(pins), width):
        check_pin(provider, pins[i : i + width])


def references(tree, owners, value, count_key, allow_skip=False):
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
        yield provider, data[pos + 1 : pos + 1 + size[0]]
        pos += 1 + size[0]


def check_references(tree, owners, value, count_key):
    for provider, args in references(tree, owners, value, count_key):
        require(args, "Invalid pin reference")
        check_pin(provider, args)


def check_tree(tree):
    def expect(node, key, expected):
        require(tree.get((node, key)) == expected, f"Unexpected {key} on {node}")

    expect("/", "compatible", b"oneplus,instantnoodle\0qcom,kona\0qcom,sm8250\0")
    expect("/aliases", "i2c1", BUS.encode() + b"\0")
    for node in (
        SLIDER,
        SUPPLY,
        TLMM,
        PM_GPIO,
        I2C_STATE,
        RPMH,
        XO,
        S4A,
        S5A,
        L12A,
        UFS,
        USB_PHY,
    ):
        require(enabled(tree, node), f"Disabled {node} or parent")
    for node in (I2C_STATE, SUPPLY, TLMM, PM_GPIO, RPMH, XO, S4A, S5A, L12A):
        require((node, "phandle") in tree, f"Missing handle on {node}")
    qup = BUS.rsplit("/", 1)[0]
    expect(qup, "compatible", b"qcom,geni-se-qup\0")
    expect(qup, "#address-cells", struct.pack(">I", 2))
    expect(qup, "#size-cells", struct.pack(">I", 2))
    expect(qup, "ranges", b"")
    # SE0 stays unused. Only the alert slider's I²C mode can own SE1.
    aliases = {
        qup + "/spi@980000": 0x980000,
        qup + "/i2c@980000": 0x980000,
        qup + "/spi@984000": 0x984000,
    }
    for node, address in aliases.items():
        expect(node, "reg", struct.pack(">QQ", address, 0x4000))
        expect(node, "status", b"disabled\0")
    for (node, key), value in tree.items():
        if (
            key != "reg"
            or node.rsplit("/", 1)[0] != qup
            or node == BUS
            or node in aliases
        ):
            continue
        require(value and len(value) % 16 == 0, "Malformed QUP register range")
        for first, size in struct.iter_unpack(">QQ", value):
            require(
                size
                and first + size <= 1 << 64
                and (first >= 0x988000 or first + size <= 0x980000),
                "Unexpected SE0 or SE1 register range",
            )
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
    # pinctrl-msm can rebuild the valid mask from this controller property
    # after gpiolib has applied gpio-reserved-ranges.
    require((TLMM, "gpios") not in tree, "Unexpected TLMM valid GPIO list")
    expect(SPMI, "compatible", b"qcom,spmi-pmic-arb\0")
    expect(SPMI, "#address-cells", struct.pack(">I", 2))
    expect(SPMI, "#size-cells", bytes(4))
    expect(SPMI, "interrupt-controller", b"")
    expect(SPMI, "#interrupt-cells", struct.pack(">I", 4))
    expect(PM8150, "compatible", b"qcom,pm8150\0qcom,spmi-pmic\0")
    expect(PM8150, "reg", struct.pack(">II", 0, 0))
    expect(PM8150, "#address-cells", struct.pack(">I", 1))
    expect(PM8150, "#size-cells", bytes(4))
    expect(PM_GPIO, "compatible", b"qcom,pm8150-gpio\0qcom,spmi-gpio\0")
    expect(PM_GPIO, "reg", struct.pack(">I", 0xC000))
    expect(
        PM_GPIO, "gpio-ranges", tree[PM_GPIO, "phandle"] + struct.pack(">III", 0, 0, 10)
    )
    for node in NFC_PINS:
        for key in ("#gpio-cells", "#interrupt-cells"):
            expect(node, key, struct.pack(">I", 2))
        for key in ("gpio-controller", "interrupt-controller"):
            expect(node, key, b"")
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
    # S4A supplies UFS and L12A supplies the USB PHY. Their descriptions
    # must remain intact even though the NFC client is absent.
    expect(S4A, "compatible", b"regulator-fixed\0")
    expect(S4A, "regulator-always-on", b"")
    for key in ("gpio", "gpios"):
        require((S4A, key) not in tree, "Unexpected S4A enable GPIO")
    bank = L12A.rsplit("/", 1)[0]
    expect(bank, "compatible", b"qcom,pm8150-rpmh-regulators\0")
    expect(bank, "qcom,pmic-id", b"a\0")
    for node, name in ((S4A, b"vreg_s4a_1p8\0"), (L12A, b"vreg_l12a_1p8\0")):
        expect(node, "regulator-name", name)
        for key in ("regulator-min-microvolt", "regulator-max-microvolt"):
            expect(node, key, struct.pack(">I", 1800000))
    # S5A is always on in Linux. Its child L12A can lose its only
    # Linux vote independently of S5A and BB3 as the USB PHY sleeps.
    expect(bank, "vdd-l7-l12-l14-l15-supply", tree[S5A, "phandle"])
    expect(S5A, "regulator-name", b"vreg_s5a_1p9\0")
    expect(S5A, "regulator-min-microvolt", struct.pack(">I", 1824000))
    expect(S5A, "regulator-max-microvolt", struct.pack(">I", 2040000))
    expect(S5A, "regulator-always-on", b"")
    for key in ("regulator-always-on", "regulator-boot-on"):
        require((L12A, key) not in tree, "Unexpected L12A enable constraint")
    require((L12A, "regulator-coupled-with") not in tree, "Coupled L12A supply")
    require(
        (L12A, "qcom,always-wait-for-ack") not in tree, "Changed L12A completion policy"
    )
    for (node, key), value in tree.items():
        require(
            not node.startswith(L12A + "/regulator-state-"), "L12A suspend override"
        )
        if key.endswith("-supply") and enabled(tree, node):
            require(len(value) == 4, "Malformed regulator supply reference")
            if value == tree[L12A, "phandle"]:
                require(
                    (node, key) == (USB_PHY, "vdda18-supply"), "Extra L12A consumer"
                )
    expect(UFS, "compatible", b"qcom,sm8250-ufshc\0qcom,ufshc\0jedec,ufs-2.0\0")
    expect(UFS, "vccq2-supply", tree[S4A, "phandle"])
    expect(USB_PHY, "compatible", b"qcom,sm8250-usb-hs-phy\0qcom,usb-snps-hs-7nm-phy\0")
    expect(USB_PHY, "vdda18-supply", tree[L12A, "phandle"])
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

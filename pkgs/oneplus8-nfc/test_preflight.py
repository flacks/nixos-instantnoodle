"""Exercise the host preflight with a synthetic v2 boot image."""

import struct
import subprocess
import unittest

from preflight import BUS, I2C_STATE, SLIDER, SUPPLY, check_image, check_tree
from prepare import TLMM, boot_id, fdt_properties, sha

SPMI = "/soc@0/spmi@c440000"
PMIC = SPMI + "/pmic@0"
GPIO = PMIC + "/gpio@c000"

S4A = "/regulator-vreg-s4a-1p8"
L12A = "/soc@0/rsc@18200000/regulators-0/ldo12"
UFS = "/soc@0/ufshc@1d84000"
S5A = "/soc@0/rsc@18200000/regulators-0/smps5"
USB_PHY = "/soc@0/phy@88e3000"
QUP = "/soc@0/geniqup@9c0000"

DTS = b"""/dts-v1/;
/ {
    compatible = "oneplus,instantnoodle", "qcom,kona", "qcom,sm8250";
    aliases { i2c1 = &shared; };
    clocks { xo: xo-board {
        compatible = "fixed-clock"; #clock-cells = <0>;
        clock-frequency = <38400000>; clock-output-names = "xo_board";
    }; };
    s4a: regulator-vreg-s4a-1p8 {
        compatible = "regulator-fixed"; regulator-name = "vreg_s4a_1p8";
        regulator-min-microvolt = <1800000>; regulator-max-microvolt = <1800000>;
        regulator-always-on;
    };
    soc@0 {
        ufshc@1d84000 {
            compatible = "qcom,sm8250-ufshc", "qcom,ufshc", "jedec,ufs-2.0";
            vccq2-supply = <&s4a>;
        };
        phy@88e3000 {
            compatible = "qcom,sm8250-usb-hs-phy", "qcom,usb-snps-hs-7nm-phy";
            vdda18-supply = <&l12a>;
        };
        spmi@c440000 {
            compatible = "qcom,spmi-pmic-arb";
            #address-cells = <2>; #size-cells = <0>;
            interrupt-controller; #interrupt-cells = <4>;
            pmic@0 {
                compatible = "qcom,pm8150", "qcom,spmi-pmic";
                reg = <0 0>; #address-cells = <1>; #size-cells = <0>;
                pmgpio: gpio@c000 {
                    compatible = "qcom,pm8150-gpio", "qcom,spmi-gpio";
                    reg = <0xc000>; gpio-ranges = <&pmgpio 0 0 10>;
                    gpio-controller; #gpio-cells = <2>;
                    interrupt-controller; #interrupt-cells = <2>;
                    state: default-state { group { pins = "gpio6"; }; };
                };
            };
        };
        keys { pinctrl-0 = <&state>; gpios = <&pmgpio 7 0>; };
        tlmm: pinctrl@f100000 {
            compatible = "qcom,sm8250-pinctrl";
            gpio-controller; #gpio-cells = <2>;
            interrupt-controller; #interrupt-cells = <2>;
            gpio-reserved-ranges = <28 4>, <40 4>;
            phandle = <1>;
            spi: spi-state { pins = "gpio28", "gpio29", "gpio30", "gpio31"; };
            bus: qup-i2c1-default-state { pins = "gpio4", "gpio5"; function = "qup1"; drive-strength = <2>; bias-disable; };
            pci: pcie1-default-state { clkreq-pins { pins = "gpio83"; }; };
        };
        geniqup@9c0000 {
            compatible = "qcom,geni-se-qup";
            #address-cells = <2>; #size-cells = <2>; ranges;
            spi@980000 {
                compatible = "qcom,geni-spi"; reg = <0 0x980000 0 0x4000>;
                status = "disabled"; pinctrl-0 = <&spi>;
            };
            i2c@980000 {
                compatible = "qcom,geni-i2c"; reg = <0 0x980000 0 0x4000>;
                status = "disabled";
            };
            spi@984000 {
                compatible = "qcom,geni-spi"; reg = <0 0x984000 0 0x4000>;
                status = "disabled";
            };
            shared: i2c@984000 {
                compatible = "qcom,geni-i2c";
                reg = <0 0x984000 0 0x4000>;
                #address-cells = <1>; #size-cells = <0>;
                status = "okay"; pinctrl-names = "default"; pinctrl-0 = <&bus>;
                alert-slider@18 {
                    compatible = "oneplus,ist8801-alert-slider";
                    reg = <0x18>; oneplus,up-address = <0x19>; vdd-supply = <&vdd>;
                };
            };
        };
        rsc@18200000 {
            compatible = "qcom,rpmh-rsc";
            rpmh: clock-controller {
                compatible = "qcom,sm8250-rpmh-clk"; #clock-cells = <1>;
                clocks = <&xo>; clock-names = "xo";
            };
            regulators-0 {
                compatible = "qcom,pm8150-rpmh-regulators"; qcom,pmic-id = "a";
                vdd-l7-l12-l14-l15-supply = <&s5a>;
                s5a: smps5 {
                    regulator-name = "vreg_s5a_1p9";
                    regulator-always-on;
                    regulator-min-microvolt = <1824000>; regulator-max-microvolt = <2040000>;
                };
                l12a: ldo12 {
                    regulator-name = "vreg_l12a_1p8";
                    regulator-min-microvolt = <1800000>; regulator-max-microvolt = <1800000>;
                };
            };
            regulators-1 { vdd: ldo10 {
                regulator-name = "vreg_l10c_3p0";
                regulator-min-microvolt = <3000000>; regulator-max-microvolt = <3312000>;
            }; };
        };
        pcie { status = "disabled"; child { pinctrl-0 = <&pci>; }; };
        display { clocks = <&xo>, <&rpmh 1>; };
        audio: audio-gpio { gpio-controller; #gpio-cells = <2>; };
        microphone { reset-gpios = <&audio 7 0>; };
    };
};"""


def u32(*values):
    return struct.pack(f">{len(values)}I", *values)


class Preflight(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        dtb = subprocess.run(
            ["dtc", "-I", "dts", "-O", "dtb"],
            input=DTS,
            check=True,
            capture_output=True,
        ).stdout
        cls.tree = fdt_properties(dtb)
        header = bytearray(4096)
        header[:8] = b"ANDROID!"
        parts = [b"k", b"r", b"", b"", dtb]
        for pos, n in [
            (8, 1),
            (16, 1),
            (36, 4096),
            (40, 2),
            (1644, 1660),
            (1648, len(dtb)),
        ]:
            struct.pack_into("<I", header, pos, n)
        header[576:608] = boot_id(parts)
        cls.image = bytes(header) + b"".join(p + bytes(-len(p) % 4096) for p in parts)

    def reject(self, changes):
        with self.subTest(keys=list(changes)), self.assertRaises(ValueError):
            check_tree(self.tree | changes)

    def test_read_only_and_digest(self):
        check_image(self.image, sha(self.image))
        with self.assertRaisesRegex(ValueError, "digest mismatch"):
            check_image(self.image, "0" * 64)
        damaged = self.image[:4096] + b"x" + self.image[4097:]
        with self.assertRaisesRegex(ValueError, "payload digest"):
            check_image(damaged, sha(damaged))

    def test_board_and_bus(self):
        for key, value in [
            (("/", "compatible"), b"other\0oneplus,instantnoodle\0"),
            (("/aliases", "i2c1"), b"/other\0"),
            ((BUS, "reg"), u32(0, 0x984001, 0, 0x4000)),
            ((BUS, "clock-frequency"), u32(400000)),
            ((BUS, "qcom,clk-freq-out"), u32(400000)),
            ((BUS, "#address-cells"), u32(2)),
            ((I2C_STATE, "pins"), b"gpio5\0gpio6\0"),
            ((BUS.rsplit("/", 1)[0], "status"), b"disabled\0"),
            ((SLIDER, "reg"), u32(0x19)),
            ((SLIDER, "oneplus,up-address"), u32(0x28)),
            ((SLIDER, "vdd-supply"), u32(1)),
            ((SUPPLY, "regulator-name"), b"other\0"),
        ]:
            self.reject({key: value})
        for address in (0x18, 0x19, 0x28):
            client = BUS + f"/other@{address:x}"
            self.reject(
                {(client, "reg"): u32(address), (client, "status"): b"disabled\0"}
            )

    def test_clock_source(self):
        provider = "/soc@0/rsc@18200000/clock-controller"
        xo = "/clocks/xo-board"
        for key, value in [
            ((xo, "clock-frequency"), u32(19200000)),
            ((xo, "#clock-cells"), u32(1)),
            ((xo, "status"), b"disabled\0"),
            ((provider, "compatible"), b"qcom,other\0"),
            ((provider, "clocks"), u32(1)),
            ((provider, "#clock-cells"), u32(2)),
            ((provider, "clock-names"), b"other\0"),
            (("/soc@0/rsc@18200000", "status"), b"disabled\0"),
        ]:
            self.reject({key: value})

    def test_clock_users(self):
        provider = "/soc@0/rsc@18200000/clock-controller"
        rpmh = self.tree[provider, "phandle"]
        xo = self.tree["/clocks/xo-board", "phandle"]
        other = {("/other", "phandle"): u32(99), ("/other", "#clock-cells"): u32(1)}
        for index in (4, 5):
            bb3 = rpmh + u32(index)
            # Skip disabled subtrees. Clock IDs are local to their provider.
            check_tree(
                self.tree
                | other
                | {
                    ("/soc@0/pcie/child", "clocks"): bb3,
                    ("/x", "clocks"): xo + u32(99, index) + rpmh + u32(0),
                    ("/x", "assigned-clock-parents"): u32(0) + xo,
                }
            )
            for key in ("clocks", "assigned-clocks", "assigned-clock-parents"):
                self.reject({("/x", key): xo + rpmh + u32(1) + bb3})
            self.reject({("/x", "assigned-clock-parents"): u32(0) + bb3})
            self.reject({(provider, "protected-clocks"): u32(1, index)})
        for malformed in (rpmh, xo + rpmh, u32(999), u32(0), b"bad"):
            self.reject({("/x", "clocks"): malformed})

    def test_rpmh_provider_table(self):
        provider = "/soc@0/rsc@18200000/clock-controller"
        rpmh = self.tree[provider, "phandle"]
        # The vendor BB3 indices select RF1 on Linux. The SM8250 table
        # lacks both the vendor CLKD4 indices and the generic RF4 pair.
        check_tree(self.tree | {("/x", "clocks"): rpmh + u32(6) + rpmh + u32(7)})
        for index in (8, 9, 16, 17, 19, 20):
            for key in ("clocks", "assigned-clocks", "assigned-clock-parents"):
                self.reject({("/x", key): rpmh + u32(index)})
            self.reject({(provider, "protected-clocks"): u32(index)})
        for name in (b"qcom,kona-rpmh-clk", b"qcom,sm8250-rpmh-clk"):
            self.reject({("/other", "compatible"): b"vendor,other\0" + name + b"\0"})

    def test_shared_rails(self):
        for rail in (S4A, L12A):
            for key in ("regulator-min-microvolt", "regulator-max-microvolt"):
                self.reject({(rail, key): u32(1900000)})
            self.reject({(rail, "regulator-name"): b"unrelated\0"})
        for node in (S4A, L12A, UFS, USB_PHY):
            self.reject({(node, "status"): b"disabled\0"})
        self.reject({(S4A, "compatible"): b"regulator-fixed-clock\0"})
        for node in (UFS, USB_PHY):
            self.reject({(node, "compatible"): b"unrelated\0"})
        self.reject({(S4A, "regulator-always-on"): u32(0)})
        for prop in ("gpio", "gpios"):
            self.reject({(S4A, prop): u32(1, 16, 0)})
        self.reject({(L12A.rsplit("/", 1)[0], "qcom,pmic-id"): b"c\0"})
        self.reject({(UFS, "vccq2-supply"): self.tree[L12A, "phandle"]})
        self.reject({(USB_PHY, "vdda18-supply"): self.tree[S4A, "phandle"]})
        for key in ((S4A, "regulator-always-on"), (L12A, "phandle")):
            tree = self.tree.copy()
            del tree[key]
            with self.assertRaises(ValueError):
                check_tree(tree)

    def test_clock_driver_supply(self):
        bank = L12A.rsplit("/", 1)[0]
        handle = self.tree[L12A, "phandle"]
        self.reject({(bank, "vdd-l7-l12-l14-l15-supply"): self.tree[S4A, "phandle"]})
        self.reject({(S5A, "status"): b"disabled\0"})
        self.reject({(S5A, "regulator-name"): b"wrong\0"})
        self.reject({(S5A, "regulator-min-microvolt"): u32(1800000)})
        self.reject({(S5A, "regulator-max-microvolt"): u32(2000000)})
        for key in ("phandle", "regulator-always-on"):
            tree = self.tree.copy()
            del tree[S5A, key]
            with self.assertRaises(ValueError):
                check_tree(tree)
        for key in ("regulator-always-on", "regulator-boot-on"):
            self.reject({(L12A, key): b""})
        self.reject({(L12A, "qcom,always-wait-for-ack"): b""})
        self.reject({(L12A, "regulator-coupled-with"): self.tree[S5A, "phandle"]})
        self.reject({(L12A + "/regulator-state-mem", "regulator-on-in-suspend"): b""})
        for raw in (handle, handle + u32(0), u32(0) + handle, handle[:3]):
            self.reject({("/other", "vdd-supply"): raw})
        check_tree(self.tree | {("/soc@0/pcie/child", "vdd-supply"): handle})

    def test_reserved_spi_lines(self):
        self.reject({(TLMM, "gpios"): u32(1, 1, 28)})
        key = TLMM, "gpio-reserved-ranges"
        check_tree(self.tree | {key: u32(28, 2, 30, 2, 40, 4)})
        self.reject({key: u32(28, 3, 40, 4)})
        self.reject({key: u32(29, 3, 40, 4)})
        check_tree(self.tree | {key: u32(28, 4, 180, 1)})
        self.reject({key: u32(28, 4, 180, 2)})
        check_tree(self.tree | {(GPIO, "gpio-reserved-ranges"): u32(9, 1)})
        self.reject({(GPIO, "gpio-reserved-ranges"): u32(9, 2)})
        self.reject({key: u32(28, 4, 40, 0)})
        tree = self.tree.copy()
        del tree[key]
        with self.assertRaises(ValueError):
            check_tree(tree)
        self.reject({("/x", "pinctrl-0"): self.tree[TLMM + "/spi-state", "phandle"]})
        for pin in range(28, 32):
            self.reject({("/x", "reset-gpios"): u32(1, pin, 0)})
            self.reject({("/x", "interrupts-extended"): u32(1, pin, 4)})

    def test_serial_engine_modes(self):
        for node in ("spi@980000", "i2c@980000", "spi@984000"):
            self.reject({(QUP + "/" + node, "status"): b"okay\0"})
        for start in (0x980000, 0x984000, 0x97FF00, 0x987F00):
            self.reject({(QUP + "/uart", "reg"): u32(0, start, 0, 0x4000)})
        other = u32(0, 0x988000, 0, 0x4000)
        check_tree(self.tree | {(QUP + "/uart", "reg"): other})
        self.reject({(QUP + "/uart", "reg"): other + u32(0, 0x980000, 0, 4)})
        self.reject({(QUP + "/uart", "reg"): other[:-4]})
        self.reject({(QUP + "/uart", "reg"): u32(0, 0x988000, 0, 0)})
        self.reject({(QUP + "/uart", "reg"): u32(0xFFFFFFFF, 0xFFFFFFFE, 0, 4)})
        self.reject({(QUP, "#address-cells"): u32(1)})
        self.reject({(QUP, "#size-cells"): u32(1)})
        self.reject({(QUP, "ranges"): u32(0, 0x980000, 0, 0x888000, 0, 0x4000)})

    def test_vendor_pin_consumers(self):
        for suffix, pin in [
            ("ven", 83),
            ("esepwr", 83),
            ("firm", 110),
            ("irq", 111),
            ("clkreq", 7),
        ]:
            prop = "qcom,nq-" + suffix
            self.reject({("/elsewhere", prop): u32(1, pin, 0)})
            check_tree(self.tree | {("/soc@0/pcie/child", prop): u32(1, pin, 0)})

    def test_pm8150_identity(self):
        for path in (SPMI, PMIC, GPIO):
            self.reject({(path, "status"): b"disabled\0"})
            self.reject({(path, "compatible"): b"other\0"})
        for key, value in [
            ((PMIC, "reg"), u32(2, 0)),
            ((GPIO, "reg"), u32(0xC100)),
            ((GPIO, "gpio-ranges"), u32(1, 0, 0, 10)),
            ((GPIO, "#gpio-cells"), u32(1)),
            ((GPIO, "#interrupt-cells"), u32(3)),
            ((GPIO, "interrupt-parent"), u32(1)),
            ((SPMI, "#interrupt-cells"), u32(2)),
        ]:
            self.reject({key: value})

    def test_pm8150_gpio3(self):
        pm = self.tree[GPIO, "phandle"]
        state = GPIO + "/default-state/group"
        self.reject({(state, "pins"): b"gpio6\0gpio3\0"})
        self.reject({(state, "groups"): b"gpio3\0"})
        self.reject({(GPIO, "gpio-reserved-ranges"): u32(0, 1, 2, 1)})
        hog = GPIO + "/hog"
        self.reject({(hog, "gpio-hog"): b"", (hog, "gpios"): u32(1, 0, 3, 1)})
        for key in ("gpios", "reset-gpio", "qcom,nq-ven", "interrupts-extended"):
            self.reject({("/x", key): u32(1, 3, 0) + pm + u32(3, 0)})
        self.reject({("/x", "interrupt-parent"): pm, ("/x/y", "interrupts"): u32(3, 4)})
        self.reject({(GPIO + "/x", "interrupts"): u32(6, 4, 3, 4)})
        other = SPMI + "/pmic@2/gpio@c000"
        check_tree(
            self.tree
            | {
                (other, "phandle"): u32(99),
                (other, "#gpio-cells"): u32(2),
                (other, "#interrupt-cells"): u32(2),
                (other + "/state", "phandle"): u32(98),
                (other + "/state", "pins"): b"gpio3\0",
                ("/x", "pinctrl-1"): u32(98),
                ("/x", "gpios"): u32(1, 3, 0, 99, 3, 0) + pm + u32(2, 0),
                ("/x", "interrupts-extended"): u32(1, 3, 4, 99, 3, 4),
                (GPIO, "gpio-reserved-ranges"): u32(1, 1, 3, 1),
                ("/soc@0/pcie/child", "gpios"): pm + u32(3, 0),
            }
        )

    def test_pm8150_spmi_irq(self):
        irq = u32(0, 0xC2, 0, 4)
        # Real images omit the SPMI phandle. The bus still supplies the
        # interrupt domain for child nodes without an explicit parent.
        self.reject(
            {
                ("/", "interrupt-parent"): u32(1),
                (PMIC + "/x", "interrupts"): u32(0, 8, 0, 3) + irq,
            }
        )
        self.reject({(PMIC + "/x", "interrupts"): irq[:-4]})
        self.reject(
            {
                (SPMI, "phandle"): u32(99),
                ("/x", "interrupt-parent"): u32(99),
                ("/x/y", "interrupts"): irq,
            }
        )
        self.reject(
            {(SPMI, "phandle"): u32(99), ("/x", "interrupts-extended"): u32(99) + irq}
        )
        check_tree(
            self.tree | {(PMIC + "/x", "interrupts"): u32(2, 0xC2, 0, 4, 0, 0xC3, 0, 4)}
        )

    def test_pin_owners(self):
        # The disabled PCIe ancestor and audio-controller pin 7 are valid.
        check_tree(self.tree)
        self.reject({("/soc@0/pcie", "status"): b"okay\0"})
        self.reject({(TLMM, "gpio-reserved-ranges"): u32(28, 4, 80, 5)})
        self.reject(
            {(TLMM + "/hog", "gpio-hog"): b"", (TLMM + "/hog", "gpios"): u32(7, 0)}
        )
        self.reject(
            {
                ("/x", "interrupt-parent"): u32(1),
                ("/x/child", "interrupts"): u32(111, 4),
            }
        )
        self.reject({("/x", "interrupts-extended"): u32(1, 111, 4)})
        self.reject({("/x", "phandle"): u32(1)})
        self.reject({(TLMM, "linux,phandle"): u32(127)})
        self.reject({(I2C_STATE + "/sleep", "groups"): b"gpio7\0"})
        self.reject({("/x", "gpios"): u32(1, 7)})
        self.reject({("/x", "gpio"): b"bad"})
        for pin in (7, 83, 110, 111):
            self.reject({("/x", "reset-gpios"): u32(1, 10, 0, 1, pin, 0)})


if __name__ == "__main__":
    unittest.main()

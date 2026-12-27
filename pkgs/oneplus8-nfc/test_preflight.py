"""Exercise the host preflight with a synthetic v2 boot image."""

import struct
import subprocess
import unittest

from preflight import BUS, I2C_STATE, SLIDER, SUPPLY, check_image, check_tree
from prepare import TLMM, boot_id, fdt_properties, sha

DTS = b"""/dts-v1/;
/ {
    compatible = "oneplus,instantnoodle", "qcom,kona", "qcom,sm8250";
    aliases { i2c1 = &shared; };
    soc@0 {
        tlmm: pinctrl@f100000 {
            compatible = "qcom,sm8250-pinctrl";
            gpio-controller; #gpio-cells = <2>;
            interrupt-controller; #interrupt-cells = <2>;
            phandle = <1>;
            bus: qup-i2c1-default-state { pins = "gpio4", "gpio5"; function = "qup1"; drive-strength = <2>; bias-disable; };
            pci: pcie1-default-state { clkreq-pins { pins = "gpio83"; }; };
        };
        geniqup@9c0000 {
            compatible = "qcom,geni-se-qup";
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
        rsc@18200000 { regulators-1 { vdd: ldo10 {
            regulator-name = "vreg_l10c_3p0";
            regulator-min-microvolt = <3000000>; regulator-max-microvolt = <3312000>;
        }; }; };
        pcie { status = "disabled"; child { pinctrl-0 = <&pci>; }; };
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

    def test_pin_owners(self):
        # The disabled PCIe ancestor and audio-controller pin 7 are valid.
        check_tree(self.tree)
        self.reject({("/soc@0/pcie", "status"): b"okay\0"})
        self.reject({(TLMM, "gpio-reserved-ranges"): u32(80, 5)})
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

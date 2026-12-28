"""Merged OxygenOS tree tests with synthetic pin groups and clock references."""

import struct
import subprocess
import unittest

from prepare import fdt_properties, sha
from stock_tree import BUS, NQ, RPMH, TLMM, XO, check_merged, check_tree


def u32(*args):
    return struct.pack(f">{len(args)}I", *args)


def merged():
    groups = []
    for state in ("active", "suspend"):
        for name, pins in (
            ("int", '"gpio111"'),
            ("enable", '"gpio83", "gpio110"'),
            ("clk_req", '"gpio7"'),
        ):
            bias = (
                "bias-disable"
                if state == "suspend" and name != "int"
                else "bias-pull-up"
            )
            groups.append(f"""
            {name}_{state}: nfc_{name}_{state} {{
                mux {{ pins = {pins}; function = "gpio"; }};
                config {{ pins = {pins}; drive-strength = <2>; {bias}; }};
            }};
            """)
    source = """
/dts-v1/;
/ {
    compatible = "qcom,kona";
    model = "Qualcomm Technologies, Inc. kona v2 SoC 19821";
    oplus,dtsi_no = <19821>;
    qcom,msm-id = <356 0x20000>;
    soc {
        clocks { xo: xo-board {
            compatible = "fixed-clock"; #clock-cells = <0>;
            clock-output-names = "xo_board"; clock-frequency = <38400000>;
        }; };
        rsc@18200000 { rpmh: qcom,rpmhclk {
            compatible = "qcom,kona-rpmh-clk"; #clock-cells = <1>;
        };
            rpmh-regulator-ldoa12 {
                compatible = "qcom,rpmh-vrm-regulator";
                qcom,resource-name = "ldoa12"; qcom,regulator-type = "pmic5-ldo";
                l12: regulator-pm8150-l12 {
                    regulator-name = "pm8150_l12"; qcom,set = <3>;
                    regulator-min-microvolt = <1800000>; regulator-max-microvolt = <1800000>;
                };
                l12ao: regulator-pm8150-l12-ao {
                    regulator-name = "pm8150_l12_ao"; qcom,set = <1>;
                    regulator-min-microvolt = <1800000>; regulator-max-microvolt = <1800000>;
                };
                regulator-pm8150-l12-so {
                    regulator-name = "pm8150_l12_so"; qcom,set = <2>; qcom,init-enable = <0>;
                    regulator-min-microvolt = <1800000>; regulator-max-microvolt = <1800000>;
                };
            };
        };
        qcom,cpufreq-hw { qcom,limits-dcvs {
            compatible = "qcom,msm-hw-limits";
            isens_vref_1p8-supply = <&l12ao>;
            isens-vref-1p8-settings = <1800000 1800000 20000>;
        }; };
        hsphy@88e3000 { vdda18-supply = <&l12>; };
        hsphy@88e4000 { vdda18-supply = <&l12>; };
        qcom,dsi-display-primary { clocks = <&xo>, <&rpmh 4>; };
        tlmm: pinctrl@f000000 {
            compatible = "qcom,kona-pinctrl"; #gpio-cells = <2>; #interrupt-cells = <2>;
            nfc { PIN_GROUPS };
        };
        i2c@984000 {
            compatible = "qcom,i2c-geni"; pinctrl-names = "default", "sleep";
            reg = <0x984000 0x4000>; #address-cells = <1>; #size-cells = <0>;
            qcom,clk-freq-out = <400000>;
            nq@28 {
                compatible = "qcom,nq-nci"; reg = <0x28>;
                interrupt-parent = <&tlmm>; interrupts = <111 0>; interrupt-names = "nfc_irq";
                qcom,nq-irq = <&tlmm 111 0>; qcom,nq-ven = <&tlmm 83 0>;
                qcom,nq-firm = <&tlmm 110 0>; qcom,nq-clkreq = <&tlmm 7 0>;
                pinctrl-names = "nfc_active", "nfc_suspend";
                pinctrl-0 = <&int_active &enable_active &clk_req_active>;
                pinctrl-1 = <&int_suspend &enable_suspend &clk_req_suspend>;
            };
        };
    };
};
"""
    return subprocess.run(
        ["dtc", "-I", "dts", "-O", "dtb"],
        input=source.replace("PIN_GROUPS", "".join(groups)).encode(),
        check=True,
        capture_output=True,
    ).stdout


class StockTree(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.data = merged()
        cls.tree = fdt_properties(cls.data)
        cls.rpmh = cls.tree[RPMH, "phandle"]

    def reject(self, changes):
        with self.subTest(changes=changes), self.assertRaises(ValueError):
            check_tree(self.tree | changes, 19821)

    def test_project_and_digest(self):
        self.assertEqual(check_merged(self.data, sha(self.data), 19821), ("v2", 1))
        with self.assertRaisesRegex(ValueError, "digest"):
            check_merged(self.data, "0" * 64, 19821)
        with self.assertRaises(ValueError):
            check_tree(self.tree, 19855)
        self.reject(
            {("/", "model"): b"Qualcomm Technologies, Inc. kona v2 SoC 19855\0"}
        )
        self.reject({("/", "qcom,msm-id"): u32(356, 0x20001)})

    def test_pins(self):
        self.reject({(BUS, "status"): b"disabled\0"})
        self.reject({(BUS, "reg"): u32(0x980000, 0x4000)})
        self.reject({(BUS, "#address-cells"): u32(0)})
        self.reject({(BUS, "#size-cells"): u32(1)})
        self.reject({(BUS, "qcom,clk-freq-out"): u32(100000)})
        self.reject({(NQ, "qcom,nq-ven"): self.tree[TLMM, "phandle"] + u32(6, 0)})
        self.reject({(NQ, "pinctrl-0"): self.tree[NQ, "pinctrl-1"]})
        self.reject({(NQ, "pinctrl-names"): b"default\0sleep\0"})
        group = TLMM + "/nfc/nfc_enable_suspend"
        self.reject({(group + "/config", "bias-pull-up"): b""})
        self.reject({(group + "/config", "output-high"): b""})
        self.reject({(group + "/mux", "pins"): b"gpio110\0"})
        for prop in (
            "qcom,clk-src",
            "qcom,nq-vdd-1p8-supply",
            "qcom,nq-esepwr",
            "clocks",
        ):
            self.reject({(NQ, prop): self.tree[XO, "phandle"]})

    def test_stock_clock_supply(self):
        rail = "/soc/rsc@18200000/rpmh-regulator-ldoa12/regulator-pm8150-l12"
        sensor = "/soc/qcom,cpufreq-hw/qcom,limits-dcvs"
        self.reject({(sensor, "isens_vref_1p8-supply"): self.tree[rail, "phandle"]})
        self.reject({(sensor, "isens-vref-1p8-settings"): u32(1800000, 1800000, 0)})
        self.reject({("/soc/qcom,cpufreq-hw", "status"): b"disabled\0"})
        self.reject({(rail + "-so", "qcom,init-enable"): u32(1)})
        self.reject({(rail + "-ao", "qcom,set"): u32(2)})
        self.reject({(rail, "regulator-max-microvolt"): u32(1900000)})
        self.reject(
            {
                ("/soc/hsphy@88e4000", "vdda18-supply"): self.tree[
                    rail + "-ao", "phandle"
                ]
            }
        )
        self.reject({("/extra", "foo-supply"): self.tree[rail, "phandle"]})
        self.reject({("/extra", "foo-supply"): self.tree[rail, "phandle"] + u32(0)})
        self.reject({(rail + "-ao", "qcom,init-enable"): u32(1)})
        self.reject({(rail + "-ao", "regulator-always-on"): b""})

    def test_clock_providers(self):
        self.reject({(RPMH, "compatible"): b"qcom,sm8250-rpmh-clk\0"})
        self.reject({(RPMH, "#clock-cells"): u32(0)})
        self.reject({("/x", "compatible"): b"qcom,kona-rpmh-clk\0"})
        self.reject({("/x", "phandle"): self.rpmh})
        self.reject({(XO, "clock-frequency"): u32(19200000)})
        self.reject({("/soc/qcom,dsi-display-primary", "clocks"): self.rpmh + u32(2)})
        for malformed in (self.rpmh, u32(0), u32(999)):
            self.reject({("/x", "clocks"): malformed})

    def test_other_pin_users(self):
        shared = {("/other/child", "pinctrl-0"): self.tree[NQ, "pinctrl-1"]}
        self.reject(shared)
        check_tree(self.tree | shared | {("/other", "status"): b"disabled\0"}, 19821)

    def test_clock_indices(self):
        for index in (6, 7, 16, 17, 10, 11, 18, 19):
            ref = self.rpmh + u32(index)
            self.reject({("/x", "clocks"): self.tree[XO, "phandle"] + ref})
            for key in ("assigned-clocks", "assigned-clock-parents"):
                self.reject({("/x", key): u32(0) + ref})
            self.reject({(RPMH, "protected-clocks"): u32(index)})

    def test_unrelated_cells(self):
        # Raw phandle + index bytes can occur inside an interrupt or
        # another provider's arguments. Neither is a reference to BB3.
        ref = self.rpmh + u32(6)
        other = {
            ("/other", "phandle"): u32(99),
            ("/other", "#clock-cells"): u32(2),
            ("/x", "interrupts"): ref,
            ("/x", "clocks"): u32(99) + ref,
            ("/x", "assigned-clock-parents"): u32(0) + self.rpmh + u32(8),
            ("/off", "status"): b"disabled\0",
            ("/off/child", "clocks"): ref,
        }
        self.assertEqual(check_tree(self.tree | other, 19821), ("v2", 2))


if __name__ == "__main__":
    unittest.main()

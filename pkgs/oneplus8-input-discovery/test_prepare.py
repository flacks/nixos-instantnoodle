"""Exercise the diagnostic boot boundary, including preservation and rejection."""
import hashlib
import importlib.util
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

spec = importlib.util.spec_from_file_location("prepare", Path(__file__).with_name("prepare.py"))
p = importlib.util.module_from_spec(spec)
spec.loader.exec_module(p)


def fixture(compatible="oneplus,instantnoodle", panel_pin=61, extra_consumer=False):
    dts = f'''/dts-v1/;
    / {{ compatible = "{compatible}", "qcom,sm8250";
      soc@0 {{
        geniqup@9c0000 {{ i2c@984000 {{ status = "disabled"; marker = <123>; }}; }};
        geniqup@ac0000 {{ i2c@a8c000 {{ status = "disabled"; marker = <456>;
          pinctrl-names = "default"; pinctrl-0 = <&qup11>; }}; }};
        tlmm: pinctrl@f100000 {{
          qup11: qup-i2c11-default-state {{ pins = "gpio60", "gpio61";
            function = "qup11"; drive-strength = <2>; bias-disable; }};
          panel: panel-avdd-state {{ pins = "gpio61"; function = "gpio";
            drive-strength = <8>; output-high; }};
        }};
      }};
      regulator-panel-avdd {{ compatible = "regulator-fixed";
        gpio = <&tlmm {panel_pin} 0>; pinctrl-0 = <&panel>; pinctrl-names = "default";
        regulator-min-microvolt = <5500000>; regulator-max-microvolt = <5500000>;
        regulator-boot-on; }};
      {'other { pinctrl-0 = <&panel>; };' if extra_consumer else ''}
    }};'''
    dtb = subprocess.run(["dtc", "-I", "dts", "-O", "dtb"], input=dts.encode(),
                         check=True, capture_output=True).stdout
    header = bytearray(4096)
    header[:8] = b"ANDROID!"
    for offset, value in [(8, 6), (12, 0x8000), (16, 7), (20, 0x1000000),
                          (32, 0x100), (36, 4096), (40, 2), (1644, 1660),
                          (1648, len(dtb))]:
        struct.pack_into("<I", header, offset, value)
    struct.pack_into("<Q", header, 1652, 0x1f00000)
    header[64:68] = b"test"
    parts = [b"kernel", b"ramdisk", b"", b"", dtb]
    digest = hashlib.sha1()
    for data in parts:
        digest.update(data)
        digest.update(struct.pack("<I", len(data)))
    header[576:596] = digest.digest()
    return bytes(header) + b"".join(x + bytes(-len(x) % 4096) for x in parts)


class BootBoundary(unittest.TestCase):
    def prepare(self, image, **kwargs):
        with tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR", "/dev/shm")) as directory:
            return p.prepare(image, Path(directory), **kwargs)

    def test_haptics_releases_only_the_proven_panel_pin_claim(self):
        old = fixture()
        new, report = self.prepare(old, include_haptics=True)
        a, b = p.parse_boot(old), p.parse_boot(new)
        self.assertEqual(a[1][:-1], b[1][:-1])
        before, after = p.fdt_properties(a[1][-1]), p.fdt_properties(b[1][-1])
        expected = {(node, "status") for node in (*p.BUSES, p.HAPTICS_BUS)}
        expected |= {(p.PANEL, key) for key in ("gpio", "pinctrl-0", "pinctrl-names")}
        self.assertEqual({key for key in before.keys() | after.keys()
                          if before.get(key) != after.get(key)}, expected)
        self.assertEqual(after[(p.HAPTICS_BUS, "status")], b"okay\0")
        self.assertTrue(report["haptics_bus_enabled"])

    def test_haptics_rejects_unexpected_panel_pin_or_another_consumer(self):
        for image in [fixture(panel_pin=62), fixture(extra_consumer=True)]:
            with self.assertRaises(ValueError):
                self.prepare(image, include_haptics=True)

    def test_only_slider_bus_changes_and_haptics_stays_disabled(self):
        old = fixture()
        new, report = self.prepare(old)
        a, b = p.parse_boot(old), p.parse_boot(new)
        self.assertEqual(a[1][:-1], b[1][:-1])
        h1, h2 = bytearray(a[0]), bytearray(b[0])
        for start, end in [(576, 608), (1648, 1652)]:
            h1[start:end] = h2[start:end]
        self.assertEqual(h1, h2)
        before, after = p.fdt_properties(a[1][-1]), p.fdt_properties(b[1][-1])
        expected = {(node, "status") for node in p.BUSES}
        self.assertEqual({key for key in before.keys() | after.keys()
                          if before.get(key) != after.get(key)}, expected)
        for key in expected:
            self.assertEqual(after[key], b"okay\0")
        self.assertEqual(after[("/soc@0/geniqup@ac0000/i2c@a8c000", "status")], b"disabled\0")
        self.assertEqual(report["changed_properties"], sorted(node + "/status" for node in p.BUSES))

    def test_reject_other_device(self):
        with self.assertRaises(ValueError):
            self.prepare(fixture("oneplus,kebab"))

    def test_reject_corrupt_payload(self):
        raw = bytearray(fixture())
        raw[4096] ^= 1
        with self.assertRaises(ValueError):
            self.prepare(bytes(raw))

    def test_reject_truncated_and_unknown_header(self):
        for raw in [b"", fixture()[:-4000], fixture()[:40] + struct.pack("<I", 3) + fixture()[44:]]:
            with self.subTest(length=len(raw)), self.assertRaises(ValueError):
                self.prepare(raw)

    def test_reject_repeated_preparation(self):
        raw, _ = self.prepare(fixture())
        with self.assertRaises(ValueError):
            self.prepare(raw)

    def test_reject_nonzero_trailer(self):
        with self.assertRaises(ValueError):
            self.prepare(fixture() + b"unexpected metadata")


if __name__ == "__main__":
    unittest.main()

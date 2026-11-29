"""Check camera DT preparation against the selected, real board DTB."""

import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

from dtb import (
    CAMSS,
    FLASH_LED,
    REAR_CCI,
    REAR_LENS,
    REAR_SENSOR,
    REAR_SUPPLIES,
    SENSOR,
    SUPPLIES,
    prepare_camera,
    u32,
)
from prepare import fdt_properties

BASE = Path(sys.argv.pop(1)).read_bytes()


class CameraTreeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(prefix="oneplus8-camera-test-")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.source = self.root / "source.dtb"
        self.output = self.root / "camera.dtb"
        self.source.write_bytes(BASE)

    def change(self, node, key, kind, value):
        subprocess.run(
            ["fdtput", "-t", kind, str(self.source), node, key, value], check=True
        )

    def test_real_board_and_reapplication(self):
        prepare_camera(self.source, self.output)
        with self.assertRaisesRegex(ValueError, "already enabled"):
            prepare_camera(self.output, self.root / "twice.dtb")

    def test_other_model_rejected(self):
        self.change("/", "compatible", "s", "oneplus,kebab")
        with self.assertRaisesRegex(ValueError, "exact OnePlus 8"):
            prepare_camera(self.source, self.output)
        self.assertFalse(self.output.exists())

    def test_wrong_supply_voltage_rejected(self):
        self.change(SUPPLIES["VDIG"][0], "regulator-min-microvolt", "i", "1200000")
        with self.assertRaisesRegex(ValueError, "supply voltage"):
            prepare_camera(self.source, self.output)

    def test_active_controller_rejected(self):
        self.change(CAMSS, "status", "s", "okay")
        with self.assertRaisesRegex(ValueError, "already enabled"):
            prepare_camera(self.source, self.output)

    def test_ultrawide_stream_uses_csiphy3_and_preserves_other_cameras(self):
        prepare_camera(self.source, self.output, rear_stream=True, ultrawide_stream=True)
        tree = fdt_properties(self.output.read_bytes())
        sensor = "/soc@0/cci@ac50000/i2c-bus@1/camera@1a"
        self.assertEqual(tree[sensor, "compatible"], b"oneplus,instantnoodle-imx481\0")
        for camera, port in ((SENSOR, 2), (REAR_SENSOR, 0), (sensor, 3)):
            src = camera + "/port/endpoint"
            sink = CAMSS + f"/ports/port@{port}/endpoint"
            self.assertEqual(tree[src, "remote-endpoint"], tree[sink, "phandle"])
            self.assertEqual(tree[sink, "remote-endpoint"], tree[src, "phandle"])
        src = sensor + "/port/endpoint"
        sink = CAMSS + "/ports/port@3/endpoint"
        self.assertEqual(tree[src, "data-lanes"], b"".join(map(u32, (1, 2, 3, 4))))
        self.assertEqual(tree[sink, "data-lanes"], b"".join(map(u32, (0, 1, 2, 3))))
        self.assertEqual(tree[sink, "clock-lanes"], u32(7))
        self.assertEqual(tree[src, "link-frequencies"], (659200000).to_bytes(8, "big"))

    def test_ultrawide_drivers_are_exclusive(self):
        with self.assertRaisesRegex(ValueError, "Ultrawide probe and stream"):
            prepare_camera(self.source, self.output, ultrawide_probe=True, ultrawide_stream=True)

    def test_ultrawide_voltage_mismatch_rejected(self):
        self.change(
            "/soc@0/rsc@18200000/regulators-2/ldo4",
            "regulator-max-microvolt",
            "i",
            "1200000",
        )
        with self.assertRaisesRegex(ValueError, "ultrawide supply voltage"):
            prepare_camera(self.source, self.output, ultrawide_probe=True)

    def test_ultrawide_probe_coexists_with_front_and_main(self):
        prepare_camera(self.source, self.output, rear_stream=True, ultrawide_probe=True)
        tree = fdt_properties(self.output.read_bytes())
        sensor = "/soc@0/cci@ac50000/i2c-bus@1/camera@1a"
        self.assertEqual(
            tree[(sensor, "compatible")], b"oneplus,instantnoodle-imx481-probe\0"
        )
        self.assertEqual(tree[(sensor, "reg")], u32(0x1A))
        self.assertEqual(tree[(sensor, "assigned-clock-rates")], u32(19200000))
        self.assertEqual(tree[(sensor, "clocks")][-4:], u32(79))
        for name, controller, number, flags in (
            ("reset", "/soc@0/pinctrl@f100000", 78, 1),
            ("vana", "/soc@0/spmi@c440000/pmic@a/gpio@c000", 1, 0),
            ("vaf", "/soc@0/pinctrl@f100000", 159, 0),
        ):
            self.assertEqual(
                tree[(sensor, name + "-gpios")],
                tree[(controller, "phandle")] + u32(number) + u32(flags),
            )
        for name, node in [
            ("bob", SUPPLIES["BOB"][0]),
            ("vio", SUPPLIES["VIO"][0]),
            ("vdig", "/soc@0/rsc@18200000/regulators-2/ldo4"),
        ]:
            self.assertEqual(tree[(sensor, name + "-supply")], tree[(node, "phandle")])
        self.assertFalse(any(n.startswith(sensor + "/port") for n, _ in tree))
        for camera, port in [(SENSOR, 2), (REAR_SENSOR, 0)]:
            self.assertEqual(
                tree[(camera + "/port/endpoint", "remote-endpoint")],
                tree[(CAMSS + f"/ports/port@{port}/endpoint", "phandle")],
            )

    def test_macro_probe_with_front_and_main(self):
        prepare_camera(self.source, self.output, rear_stream=True, macro_probe=True)
        tree = fdt_properties(self.output.read_bytes())
        sensor = REAR_CCI + "/i2c-bus@1/camera@17"
        self.assertEqual(
            tree[sensor, "compatible"], b"oneplus,instantnoodle-gc2375-probe\0"
        )
        self.assertEqual(tree[sensor, "reg"], u32(0x17))
        self.assertEqual(tree[sensor, "assigned-clock-rates"], u32(24000000))
        self.assertEqual(tree[sensor, "clocks"][-4:], u32(75))
        tlmm = tree["/soc@0/pinctrl@f100000", "phandle"]
        self.assertEqual(tree[sensor, "reset-gpios"], tlmm + u32(144) + u32(0))
        self.assertEqual(tree[sensor, "vana-gpios"], tlmm + u32(139) + u32(0))
        for name in ("BOB", "VIO"):
            self.assertEqual(
                tree[sensor, name.lower() + "-supply"],
                tree[SUPPLIES[name][0], "phandle"],
            )
        self.assertFalse(any(node.startswith(sensor + "/port") for node, _ in tree))
        for camera, port in ((SENSOR, 2), (REAR_SENSOR, 0)):
            self.assertEqual(
                tree[camera + "/port/endpoint", "remote-endpoint"],
                tree[CAMSS + f"/ports/port@{port}/endpoint", "phandle"],
            )

    def test_macro_probe_checks_cci_bus(self):
        self.change(REAR_CCI + "/i2c-bus@1", "reg", "i", "0")
        with self.assertRaisesRegex(ValueError, "Unexpected macro CCI bus"):
            prepare_camera(self.source, self.output, macro_probe=True)

    def test_macro_probe_only_preserves_main_power_rail(self):
        prepare_camera(self.source, self.output, macro_probe=True)
        tree = fdt_properties(self.output.read_bytes())
        self.assertEqual(tree[REAR_CCI, "status"], b"okay\0")
        self.assertNotIn((REAR_SENSOR, "compatible"), tree)
        self.assertEqual(
            tree[REAR_SUPPLIES["REAR_VDIG2"][0], "regulator-min-microvolt"],
            u32(1200000),
        )

    def test_rear_probe_preserves_front_graph(self):
        front = self.root / "front.dtb"
        prepare_camera(self.source, front)
        prepare_camera(self.source, self.output, rear_probe=True)
        before = fdt_properties(front.read_bytes())
        after = fdt_properties(self.output.read_bytes())
        # Phandles can shift as the rear supplies acquire references. Resolve
        # graph links rather than assuming fixed numeric handles.
        for key, value in before.items():
            node, prop = key
            if node.startswith(CAMSS) and prop not in (
                "phandle",
                "remote-endpoint",
                "vdda-phy-supply",
                "vdda-pll-supply",
            ):
                self.assertEqual(after[key], value)
        self.assertEqual(after[(REAR_CCI, "status")], b"okay\0")
        self.assertEqual(after[(REAR_SENSOR, "reg")], u32(0x1A))
        self.assertFalse(any(n.startswith(REAR_SENSOR + "/port") for n, _ in after))
        self.assertEqual(
            after[(REAR_SUPPLIES["REAR_VDIG2"][0], "regulator-max-microvolt")],
            u32(1104000),
        )

    def test_rear_aux_supply_consumer_rejected(self):
        node = REAR_SUPPLIES["REAR_VDIG2"][0]
        self.change(node, "phandle", "x", "123456")
        self.change("/", "unexpected-supply", "x", "123456")
        with self.assertRaisesRegex(ValueError, "already has a consumer"):
            prepare_camera(self.source, self.output, rear_probe=True)

    def test_rear_voltage_mismatch_rejected(self):
        self.change(
            REAR_SUPPLIES["REAR_VDIG"][0], "regulator-min-microvolt", "i", "1200000"
        )
        with self.assertRaisesRegex(ValueError, "rear camera supply voltage"):
            prepare_camera(self.source, self.output, rear_probe=True)

    def test_active_rear_controller_rejected(self):
        self.change(REAR_CCI, "status", "s", "okay")
        with self.assertRaisesRegex(ValueError, "Rear CCI already enabled"):
            prepare_camera(self.source, self.output, rear_probe=True)

    def test_rear_stream_has_two_reciprocal_camera_links(self):
        prepare_camera(self.source, self.output, rear_stream=True)
        tree = fdt_properties(self.output.read_bytes())
        for sensor, port, bus, lanes in (
            (SENSOR, 2, 4, (1, 2, 3, 4)),
            (REAR_SENSOR, 0, 1, (0, 1, 2)),
        ):
            source = sensor + "/port/endpoint"
            sink = CAMSS + f"/ports/port@{port}/endpoint"
            self.assertEqual(tree[(source, "remote-endpoint")], tree[(sink, "phandle")])
            self.assertEqual(tree[(sink, "remote-endpoint")], tree[(source, "phandle")])
            for endpoint in (source, sink):
                endpoint_lanes = (
                    (0, 1, 2, 3) if port == 2 and endpoint == sink else lanes
                )
                # The accepted front graph uses the parser's D-PHY default.
                self.assertEqual(tree.get((endpoint, "bus-type"), u32(4)), u32(bus))
                self.assertEqual(
                    tree[(endpoint, "data-lanes")], b"".join(map(u32, endpoint_lanes))
                )
        self.assertEqual(
            tree[(REAR_SENSOR, "compatible")], b"oneplus,instantnoodle-imx586\0"
        )
        self.assertEqual(
            tree[(REAR_SENSOR + "/port/endpoint", "link-frequencies")],
            b"".join(rate.to_bytes(8, "big") for rate in (421203125, 711200000, 527996875)),
        )

    def test_probe_and_stream_are_mutually_exclusive(self):
        with self.assertRaisesRegex(ValueError, "mutually exclusive"):
            prepare_camera(self.source, self.output, rear_probe=True, rear_stream=True)

    def test_rear_flash_requires_rear_stream(self):
        with self.assertRaisesRegex(ValueError, "Rear flash requires rear streaming"):
            prepare_camera(self.source, self.output, rear_flash=True)

    def test_rear_flash_links_only_the_rear_sensor(self):
        prepare_camera(self.source, self.output, rear_stream=True, rear_flash=True)
        tree = fdt_properties(self.output.read_bytes())
        self.assertEqual(
            tree[(REAR_SENSOR, "flash-leds")], tree[(FLASH_LED, "phandle")]
        )
        self.assertNotIn((SENSOR, "flash-leds"), tree)
        self.assertEqual(tree[(FLASH_LED, "flash-max-microamp")], u32(1000000))
        self.assertEqual(tree[(FLASH_LED, "flash-max-timeout-us")], u32(1280000))

    def test_rear_flash_rejects_another_led_channel(self):
        self.change(FLASH_LED, "led-sources", "i", "0")
        with self.assertRaisesRegex(ValueError, "Unexpected rear flash"):
            prepare_camera(self.source, self.output, rear_stream=True, rear_flash=True)

    def test_rear_lens_has_stock_address_and_own_supply_votes(self):
        prepare_camera(self.source, self.output, rear_stream=True, rear_focus=True)
        tree = fdt_properties(self.output.read_bytes())
        self.assertEqual(tree[(REAR_LENS, "reg")], u32(0x72))
        self.assertEqual(tree[(REAR_LENS, "compatible")], b"onnn,lc898217xc\0")
        self.assertEqual(
            tree[(REAR_SENSOR, "lens-focus")], tree[(REAR_LENS, "phandle")]
        )
        self.assertEqual(
            tree[(REAR_LENS, "vana-supply")],
            tree[(REAR_SUPPLIES["REAR_VAF"][0], "phandle")],
        )
        self.assertEqual(
            tree[(REAR_LENS, "vdd-supply")], tree[(SUPPLIES["VIO"][0], "phandle")]
        )
        self.assertNotIn((SENSOR, "lens-focus"), tree)

    def test_focus_cannot_be_enabled_without_streaming(self):
        for probe in (False, True):
            with self.assertRaisesRegex(ValueError, "requires rear streaming"):
                prepare_camera(
                    self.source, self.output, rear_probe=probe, rear_focus=True
                )

    def test_focus_is_absent_from_baseline(self):
        prepare_camera(self.source, self.output, rear_stream=True)
        tree = fdt_properties(self.output.read_bytes())
        self.assertNotIn((REAR_SENSOR, "lens-focus"), tree)
        self.assertFalse(any(n == REAR_LENS for n, _ in tree))


if __name__ == "__main__":
    unittest.main()

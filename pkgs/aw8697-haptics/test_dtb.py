"""Exercise the production DT boundary without a phone or partition writes."""
import os
from pathlib import Path
import struct
import subprocess
import tempfile
import unittest

import dtb
from prepare import BUSES, HAPTICS_BUS, TLMM, fdt_properties, parse_boot
from test_prepare import fixture


class HapticTree(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory(dir=os.environ.get("TMPDIR", "/dev/shm"))
        self.addCleanup(self.scratch.cleanup)
        self.source = Path(self.scratch.name) / "source.dtb"
        self.output = Path(self.scratch.name) / "output.dtb"
        self.source.write_bytes(parse_boot(fixture())[1][-1])
        self.put(HAPTICS_BUS, "#address-cells", "1")
        self.put(HAPTICS_BUS, "#size-cells", "0")

    def put(self, node, name, value, kind="x"):
        subprocess.run(["fdtput", "-t", kind, str(self.source), node, name, value], check=True)

    def add_slider_supply(self, name="vreg_l10c_3p0", minimum=3000000,
                          maximum=3312000):
        for node in ("/soc@0/rsc@18200000",
                     "/soc@0/rsc@18200000/regulators-1", dtb.SLIDER_SUPPLY):
            subprocess.run(["fdtput", "-c", str(self.source), node], check=True)
        self.put(dtb.SLIDER_SUPPLY, "regulator-name", name, "s")
        self.put("/soc@0/rsc@18200000/regulators-1", "compatible",
                 "qcom,pm8150l-rpmh-regulators", "s")
        self.put(dtb.SLIDER_SUPPLY, "regulator-min-microvolt", f"{minimum:x}")
        self.put(dtb.SLIDER_SUPPLY, "regulator-max-microvolt", f"{maximum:x}")

    def test_qualified_drive_preserves_slider_and_unrelated_properties(self):
        dtb.prepare_haptics(self.source, self.output)
        old = fdt_properties(self.source.read_bytes())
        new = fdt_properties(self.output.read_bytes())
        self.assertEqual(new[(BUSES[0], "status")], b"disabled\0")
        self.assertEqual(new[(HAPTICS_BUS, "marker")], old[(HAPTICS_BUS, "marker")])
        self.assertEqual(new[(dtb.NODE, "reset-gpios")],
                         old[(TLMM, "phandle")] + struct.pack(">II", 72, 1))
        self.assertEqual(new[(dtb.NODE, "awinic,drive-level")], struct.pack(">I", 54))
        self.assertEqual(new[(dtb.NODE, "awinic,overdrive-level")], struct.pack(">I", 54))

    def test_reject_other_phone(self):
        self.put("/", "compatible", "oneplus,kebab", "s")
        with self.assertRaisesRegex(ValueError, "exact OnePlus 8"):
            dtb.prepare_haptics(self.source, self.output)
        self.assertFalse(self.output.exists())

    def test_slider_pair_enables_only_its_bus_and_exact_addresses(self):
        bus = BUSES[0]
        self.put(bus, "#address-cells", "1")
        self.put(bus, "#size-cells", "0")
        self.add_slider_supply()
        dtb.prepare_haptics(self.source, self.output, slider=True)
        old = fdt_properties(self.source.read_bytes())
        new = fdt_properties(self.output.read_bytes())
        node = bus + "/alert-slider@18"
        self.assertEqual(new[(bus, "status")], b"okay\0")
        self.assertEqual(new[(node, "compatible")], b"oneplus,ist8801-alert-slider\0")
        self.assertEqual(new[(node, "reg")], struct.pack(">I", 0x18))
        self.assertEqual(new[(node, "oneplus,up-address")], struct.pack(">I", 0x19))
        self.assertEqual(new[(node, "vdd-supply")], new[(dtb.SLIDER_SUPPLY, "phandle")])
        self.assertNotIn((dtb.SLIDER_SUPPLY, "phandle"), old)
        self.assertEqual(new[(HAPTICS_BUS, "marker")], old[(HAPTICS_BUS, "marker")])

    def test_slider_rejects_another_regulator(self):
        bus = BUSES[0]
        self.put(bus, "#address-cells", "1")
        self.put(bus, "#size-cells", "0")
        self.add_slider_supply("vreg_l10a_1p8")
        with self.assertRaisesRegex(ValueError, "slider supply"):
            dtb.prepare_haptics(self.source, self.output, slider=True)
        self.assertFalse(self.output.exists())

    def test_slider_rejects_wrong_supply_voltage(self):
        bus = BUSES[0]
        self.put(bus, "#address-cells", "1")
        self.put(bus, "#size-cells", "0")
        self.add_slider_supply(minimum=1800000)
        with self.assertRaisesRegex(ValueError, "slider supply"):
            dtb.prepare_haptics(self.source, self.output, slider=True)
        self.assertFalse(self.output.exists())

    def test_slider_rejects_occupied_companion_address(self):
        bus = BUSES[0]
        self.put(bus, "#address-cells", "1")
        self.put(bus, "#size-cells", "0")
        other = bus + "/other@19"
        subprocess.run(["fdtput", "-c", str(self.source), other], check=True)
        self.put(other, "reg", "19")
        with self.assertRaisesRegex(ValueError, "address 0x19"):
            dtb.prepare_haptics(self.source, self.output, slider=True)
        self.assertFalse(self.output.exists())

    def test_reject_occupied_address(self):
        other = HAPTICS_BUS + "/other@5a"
        subprocess.run(["fdtput", "-c", str(self.source), other], check=True)
        self.put(other, "reg", "5a")
        with self.assertRaisesRegex(ValueError, "already occupied"):
            dtb.prepare_haptics(self.source, self.output)
        self.assertFalse(self.output.exists())

    def test_reject_unexpected_address_format(self):
        self.put(HAPTICS_BUS, "#address-cells", "2")
        with self.assertRaisesRegex(ValueError, "bus addressing"):
            dtb.prepare_haptics(self.source, self.output)

    def test_does_not_overwrite_existing_output(self):
        self.output.write_bytes(b"keep")
        with self.assertRaises(FileExistsError):
            dtb.prepare_haptics(self.source, self.output)
        self.assertEqual(self.output.read_bytes(), b"keep")


if __name__ == "__main__":
    unittest.main()

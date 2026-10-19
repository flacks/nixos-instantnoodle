# SPDX-License-Identifier: GPL-2.0-or-later
"""Protect RGB ordering, CCT bounds and the per-handset profile boundary."""

import copy
import unittest

from software_profile import camera_tuning, software_profile


class ProfileTest(unittest.TestCase):
    def setUp(self):
        # Every packed point decodes to 511 in all four planes.
        raw = bytearray(1109)
        for point in range(221):
            offset = point * 5 + point // 51
            raw[offset : offset + 5] = bytes([255, 255, 255, 255, 0x55])
        self.raw = bytes(raw)
        self.tuning = {
            "planes": ["R", "Gr", "Gb", "B"],
            "points_per_plane": 221,
            "chain": [{"symbol": "lsc40_ife", "symbol_id": 35}],
            "golden": {
                "rows": [{"low": 1, "high": 10000, "planes": [[511] * 221] * 4}]
            },
            "ambient": {
                "rows": [
                    {
                        "low": 2400,
                        "high": 3000,
                        "planes": [[1] * 221, [2] * 221, [4] * 221, [5] * 221],
                    }
                ]
            },
        }

    def test_profile_is_rgb_row_major_with_merged_green(self):
        self.tuning["ambient"]["rows"][0]["planes"][0][17] = 6
        result = software_profile(self.tuning, self.raw)
        self.assertEqual((result["width"], result["height"]), (17, 13))
        region = result["regions"][0]
        self.assertEqual((region["low"], region["high"]), (2400, 3000))
        self.assertEqual(region["gains"][:3], [1, 3, 5])
        self.assertEqual(region["gains"][51:54], [6, 3, 5])
        self.assertEqual(len(region["gains"]), 663)

    def test_measurements_are_per_handset(self):
        changed = bytearray(self.raw)
        changed[0] = 0  # R is now 256 instead of 511 at only the first point.
        first = software_profile(self.tuning, self.raw)
        second = software_profile(self.tuning, changed)
        self.assertEqual(first["regions"][0]["gains"][0], 1)
        self.assertEqual(second["regions"][0]["gains"][0], 511 / 256)
        self.assertEqual(
            first["regions"][0]["gains"][1:], second["regions"][0]["gains"][1:]
        )

    def test_invalid_regions_and_layouts_fail(self):
        for field, value in (
            ("low", 0),
            ("high", 2000),
            ("high", 10001),
            ("low", 2400.5),
        ):
            bad = copy.deepcopy(self.tuning)
            bad["ambient"]["rows"][0][field] = value
            with self.subTest(field=field, value=value), self.assertRaises(ValueError):
                software_profile(bad, self.raw)
        bad = copy.deepcopy(self.tuning)
        bad["ambient"]["rows"] *= 2
        with self.assertRaises(ValueError):
            software_profile(bad, self.raw)
        bad = copy.deepcopy(self.tuning)
        bad["chain"][0]["symbol"] = "lsc34_ife"
        with self.assertRaises(ValueError):
            software_profile(bad, self.raw)
        with self.assertRaises(ValueError):
            software_profile(self.tuning, bytes(1109))

    def test_tuning_preserves_factory_focus_and_color_algorithms(self):
        from pathlib import Path

        import yaml

        base = Path(__file__).with_name("imx586.yaml").read_text()
        base = base.replace(
            "  - Agc:\n", "  - Agc:\n  - Af:\n      minimum: 222\n      maximum: 904\n"
        )
        original = yaml.safe_load(base)
        profile = software_profile(self.tuning, self.raw)
        combined = camera_tuning(base, profile)
        self.assertEqual(combined["algorithms"][:-1], original["algorithms"])
        self.assertEqual(
            combined["algorithms"][-2], {"Af": {"minimum": 222, "maximum": 904}}
        )
        self.assertEqual(combined["algorithms"][-1], {"Lsc": profile})

    def test_invalid_or_duplicate_tuning_is_rejected(self):
        for base in (
            "version: 2\nalgorithms: []",
            "version: 1\nalgorithms: {}",
            "version: 1\nalgorithms: [null]",
            "version: 1\nalgorithms: [{Lsc: {}}]",
        ):
            with self.subTest(base=base), self.assertRaises(ValueError):
                camera_tuning(base, {})


if __name__ == "__main__":
    unittest.main()

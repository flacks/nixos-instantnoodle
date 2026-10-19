# SPDX-License-Identifier: GPL-2.0-or-later
"""Protect stock LSC40 ordering, green merging and calibration isolation."""

import math
import unittest

from shading import calibrate_lsc40


class ShadingTest(unittest.TestCase):
    def test_calibration_precedes_green_average(self):
        ambient = [[2] * 221, [3] * 221, [5] * 221, [7] * 221]
        golden = [[400] * 221, [600] * 221, [300] * 221, [800] * 221]
        measured = [[200] * 221, [300] * 221, [300] * 221, [400] * 221]
        result = calibrate_lsc40(ambient, golden, measured)
        self.assertEqual(result, [[4] * 221, [5.5] * 221, [5.5] * 221, [14] * 221])
        self.assertEqual(ambient[1], [3] * 221)
        self.assertEqual(measured[1], [300] * 221)
        result[1][0] = 999
        self.assertEqual(result[2][0], 5.5)

    def test_handset_measurements_change_only_that_handsets_correction(self):
        ambient = [[2] * 221] * 4
        golden = [[500] * 221] * 4
        first = [[500] * 221 for _ in range(4)]
        second = [[500] * 221 for _ in range(4)]
        second[0][17] = 250
        self.assertEqual(calibrate_lsc40(ambient, golden, first)[0][17], 2)
        self.assertEqual(calibrate_lsc40(ambient, golden, second)[0][17], 4)
        self.assertEqual(first[0][17], 500)

    def test_invalid_planes_and_coefficients_fail(self):
        valid = [[1] * 221 for _ in range(4)]
        invalid = [valid[:3], [[1] * 220] * 4]
        invalid.extend(
            [[1] * 220 + [value] for _ in range(4)]
            for value in (0, -1, math.nan, math.inf, 1e100, 1e-100)
        )
        for bad in invalid:
            for role in range(3):
                arguments = [valid, valid, valid]
                arguments[role] = bad
                with self.subTest(role=role), self.assertRaises(ValueError):
                    calibrate_lsc40(*arguments)

    def test_measured_values_must_be_decoded_factory_integers(self):
        valid = [[1] * 221 for _ in range(4)]
        for value in (0.5, 1e-11, 1024):
            sample = [[value] * 221 for _ in range(4)]
            with self.assertRaises(ValueError):
                calibrate_lsc40(valid, valid, sample)


if __name__ == "__main__":
    unittest.main()

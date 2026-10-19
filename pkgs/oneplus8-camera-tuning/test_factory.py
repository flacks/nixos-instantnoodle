# SPDX-License-Identifier: GPL-2.0-or-later
"""Check the stock Semco page padding against known coefficients."""

import unittest

import factory


class FactoryTest(unittest.TestCase):
    def test_page_padding_is_skipped_without_losing_last_point(self):
        expected = [[100 + i, 200 + i, 300 + i, 400 + i] for i in range(221)]
        raw = bytearray()
        for i, values in enumerate(expected):
            if i and i % 51 == 0:
                raw.append(0xA5)
            raw.extend(v & 255 for v in values)
            raw.append(
                sum((v >> 8) << (6 - 2 * channel) for channel, v in enumerate(values))
            )
        self.assertEqual(len(raw), 1109)
        self.assertEqual(factory.decode_lsc(bytes(raw)), expected)
        with self.assertRaises(ValueError):
            factory.decode_lsc(bytes(raw[:-4]))


if __name__ == "__main__":
    unittest.main()

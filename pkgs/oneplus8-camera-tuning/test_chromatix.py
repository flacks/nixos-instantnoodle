# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise shading layouts with distinct channels, points and branches."""

import math
import struct
import unittest

import chromatix


def mesh_record(low, high, planes, extra=b""):
    record = struct.pack("<f4xf4x", low, high)
    for plane in planes:
        record += struct.pack("<221f4x", *plane)
    return record + extra


def container(entries):
    symbols = bytearray()
    values = bytearray()
    for key, name, data in entries:
        row = bytearray(72)
        struct.pack_into("<Q", row, 0, key)
        row[8:40] = name.encode().ljust(32, b"\0")
        struct.pack_into("<2Q", row, 56, len(values), len(data))
        symbols.extend(row)
        values.extend(data)
    header = bytearray(232)
    for offset, marker in (
        (0, b"QTI Chromatix Header"),
        (32, b"Parameter Parser V2.0.0\0"),
    ):
        header[offset : offset + len(marker)] = marker
    struct.pack_into("<II", header, 152, 160, 3)
    offset = len(header)
    for index, data in enumerate((symbols, values, b"")):
        struct.pack_into("<3Q", header, 160 + index * 24, index, offset, len(data))
        offset += len(data)
    return bytes(header + symbols + values)


def fixture(version=40, duplicate=False):
    prefix = f"lsc{version}"
    root = bytearray(192 if version == 40 else 160)
    struct.pack_into("<4Q", root, len(root) - 32, 1, 2, 1, 8)
    entries = [(1, f"{prefix}_ife", root)]
    if duplicate:
        entries.append((9, f"{prefix}_ife", root))
    for key, suffix, size in (
        (2, "lens_position", 32),
        (3, "drc_gain", 32),
        (4, "hdr_aec", 64),
        (5, "led_idx", 24),
    ):
        row = bytearray(size)
        struct.pack_into("<2Q", row, size - 16, 2 if key == 5 else 1, key + 1)
        entries.append((key, f"mod_{prefix}_{suffix}_data", row))
    aec = bytearray(96)
    struct.pack_into("<2Q", aec, 32, 2, 7)
    struct.pack_into("<2Q", aec, 80, 1, 10)
    entries.append((6, f"mod_{prefix}_aec_data", aec))
    planes = [
        [1 + channel + point / 1000 for point in range(221)] for channel in range(4)
    ]
    tail = bytes(range(48)) if version == 40 else b""
    entries.extend(
        [
            (
                7,
                f"mod_{prefix}_cct_data",
                mesh_record(2400, 3000, planes, tail)
                + mesh_record(5000, 6500, planes, tail),
            ),
            (
                8,
                f"mod_{prefix}_golden_cct_data",
                mesh_record(1, 10000, [[1023 - i] * 221 for i in range(4)]),
            ),
            (
                10,
                f"mod_{prefix}_cct_data",
                mesh_record(1, 10000, [[1] * 221] * 4, tail),
            ),
        ]
    )
    return entries, planes


class ChromatixTest(unittest.TestCase):
    def test_both_versions_preserve_channels_points_and_golden_units(self):
        for version in (34, 40):
            with self.subTest(version=version):
                entries, expected = fixture(version)
                result = chromatix.decode_shading(
                    container(entries), f"lsc{version}_ife"
                )
                self.assertEqual(result["ambient"]["symbol_id"], 7)
                self.assertEqual(len(result["ambient"]["rows"]), 2)
                first = result["ambient"]["rows"][0]
                self.assertEqual((first["low"], first["high"]), (2400, 3000))
                for observed, plane in zip(first["planes"], expected):
                    for actual, value in zip(observed, plane):
                        self.assertAlmostEqual(actual, value, places=6)
                self.assertEqual(result["golden"]["rows"][0]["planes"][2], [1021] * 221)
                self.assertEqual(
                    first["extra_hex"], bytes(range(48)).hex() if version == 40 else ""
                )

    def test_selecting_other_aec_branch_does_not_reuse_first_table(self):
        entries, _ = fixture()
        result = chromatix.decode_shading(
            container(entries), "lsc40_ife", branches=(0, 0, 0, 0, 1)
        )
        self.assertEqual(result["ambient"]["symbol_id"], 10)
        self.assertEqual(result["ambient"]["rows"][0]["planes"], [[1] * 221] * 4)
        self.assertEqual(result["chain"][-1]["branch"], 1)

    def test_ambiguous_root_requires_explicit_symbol(self):
        entries, _ = fixture(duplicate=True)
        blob = container(entries)
        with self.assertRaises(ValueError):
            chromatix.decode_shading(blob, "lsc40_ife")
        self.assertEqual(
            chromatix.decode_shading(blob, "lsc40_ife", symbol_id=9)["chain"][0][
                "symbol_id"
            ],
            9,
        )

    def test_bad_headers_sections_symbols_and_references_fail(self):
        entries, _ = fixture()
        valid = container(entries)
        invalid = []
        for offset, data in (
            (0, b"bad"),
            (152, struct.pack("<I", len(valid))),
            (184, struct.pack("<Q", 0)),
            (176, struct.pack("<Q", len(valid))),
            (288, struct.pack("<Q", len(valid))),
        ):
            blob = bytearray(valid)
            blob[offset : offset + len(data)] = data
            invalid.append(bytes(blob))
        invalid.extend([valid[:151], valid[:-1], container(entries + [entries[0]])])
        changed = list(entries)
        changed[1] = (2, "unexpected_layout", changed[1][2])
        invalid.append(container(changed))
        invalid.append(container([entry for entry in entries if entry[0] != 8]))
        for blob in invalid:
            with (
                self.subTest(size=len(blob), prefix=blob[:3]),
                self.assertRaises(ValueError),
            ):
                chromatix.decode_shading(blob, "lsc40_ife")

    def test_branch_count_and_record_extent_are_checked(self):
        entries, _ = fixture()
        for branches in ((0,), (0, 0, 0, 0, -1), (0, 0, 0, 0, 2)):
            with self.assertRaises(ValueError):
                chromatix.decode_shading(
                    container(entries), "lsc40_ife", branches=branches
                )
        changed = [
            (key, name, data[:-1] if key == 7 else data) for key, name, data in entries
        ]
        with self.assertRaises(ValueError):
            chromatix.decode_shading(container(changed), "lsc40_ife")

    def test_nonfinite_nonpositive_gains_and_invalid_cct_fail(self):
        entries, _ = fixture()
        for offset, value in (
            (0, 7000),
            (8, math.nan),
            (16, 0),
            (16 + 3 * 888 + 220 * 4, math.inf),
        ):
            changed = []
            for key, name, data in entries:
                if key == 7:
                    data = bytearray(data)
                    struct.pack_into("<f", data, offset, value)
                changed.append((key, name, data))
            with self.assertRaises(ValueError):
                chromatix.decode_shading(container(changed), "lsc40_ife")


if __name__ == "__main__":
    unittest.main()

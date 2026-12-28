"""Fabricated clock rows and a small command database. No firmware needed."""

import struct
import unittest

from stock_clock import check, check_tables, check_vrm

DB = b"""Command DB DUMP
Slave VRM (v1.0)
-------------------------
0x40600: rfclkd4 [01 00 00 00]
0x42700: lnbclka1 [01 00 00 00]
0x42700: vrm.xob [01 00 00 00]
0x42800: lnbclka2 [01 00 00 00]
0x42900: lnbclka3 [01 00 00 00]
0x42a00: rfclka1 [01 00 00 00]
0x42b00: rfclka3 [01 00 00 00]
0x43300: rfclkd3 [01 00 00 00]
0x40600: rfclkd4 [01 00 00 00]
"""


def fixture():
    data = bytearray(203372)

    def store(address, *words):
        if address >= 0x80818000:
            offset = address - 0x80818000 + 0x2D2BC
        elif address >= 0x80810000:
            offset = address - 0x80810000 + 0x2BF38
        else:
            offset = address + 0x3000
        struct.pack_into(f"<{len(words)}I", data, offset, *words)

    # Move all three pointer arrays and both sets of records.
    store(0x1497C, 0x80818000, 0x80818020, 0x80818040)
    store(0x80818000, 0x80810000, 0, 0, 0x80810100)
    store(0x80818020, 0x80810200, 0, 0, 0x80810300)
    store(0x80818040, 0x80810400, 0, 0, 0x80810500)

    def name(index, value):
        pos = 0x11000 + 16 * index
        encoded = value.encode()
        data[0x3000 + pos : 0x3000 + pos + len(encoded)] = encoded
        return pos

    for slot, label in enumerate(
        ("lnbclka1", "lnbclka2", "lnbclka3", "rfclka1", "rfclka2", "rfclka3"), 1
    ):
        store(0x80810200 + 8 * slot, name(slot, label))
        if slot != 5:
            store(0x80810400 + 12 * (slot - 1), 1)
            store(0x80810000 + 16 * slot, 0x80810338)
    store(0x8081020C, name(7, "vrm.xob"))
    store(0x80810330, name(8, "rfclkd3"), 0, name(9, "rfclkd4"))
    for slot in (6, 7):
        store(0x80810500 + 12 * (slot - 1), 1)
    store(0x80810170, 0, 0x80810600, 5, 0)
    store(0x80810600, 0x80810208, 0x80810210, 0x80810218, 0x80810220, 0x80810230)
    return data, store


class TestClock(unittest.TestCase):
    def test_reviewed_relationship(self):
        check_tables(fixture()[0])
        check_vrm(DB)

    def test_table_mutations(self):
        for addr, value in (
            (0x14980, 0x80811382),  # unaligned pointer
            (0x14980, 0x80811384),  # out of range for a pointer
            (0x80810218, 0x14F07),  # truncated name
            (0x80810418, 0),  # BB3 disabled
            (0x80810430, 1),  # reserved gap activated
            (0x80810548, 0),  # parent disabled
            (0x80810030, 0x80810330),  # BB3 names adjacent D clock instead
            (0x80810060, 0),  # missing sibling back reference
            (0x80810178, 4),  # wrong child count
            (0x80810608, 0x80810210),  # repeated child
            (0x8081020C, 0),  # missing BB1 alias
        ):
            with self.subTest(addr=hex(addr)), self.assertRaises(ValueError):
                data, store = fixture()
                store(addr, value)
                check_tables(data)

    def test_database_mutations(self):
        for data in (
            DB.replace(b"0x40600", b"0x40700", 1),
            DB.replace(b"0x42900", b"0x42904"),
            DB.replace(b"vrm.xob", b"vrm.bad"),
            DB.replace(b"lnbclka3 [01", b"lnbclka3 [00"),
            DB.replace(b"Slave VRM", b"Slave ARC"),
            DB + b"0x42900: alias [01 00 00 00]\n",
            DB + b"0x45000: rfclka2 [01 00 00 00]\n",
            DB + DB,
        ):
            with self.subTest(data=data), self.assertRaises(ValueError):
                check_vrm(data)

    def test_unreviewed_image_rejected_before_decoding(self):
        with self.assertRaisesRegex(ValueError, "AOP"):
            check(fixture()[0], DB)


if __name__ == "__main__":
    unittest.main()

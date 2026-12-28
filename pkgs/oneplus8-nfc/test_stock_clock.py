"""Fabricated clock and regulator rows and a small command database. No firmware needed."""

import struct
import unittest

from stock_clock import check, check_tables, check_vrm

DB = b"""Command DB DUMP
Slave VRM (v1.0)
-------------------------
0x40000: smpa4 [01 00 00 00]
0x40100: smpa5 [01 00 00 00]
0x40600: rfclkd4 [01 00 00 00]
0x40000: smpa4 [01 00 00 00]
0x40100: smpa5 [01 00 00 00]
0x42200: ldoa7 [01 00 00 00]
0x42300: ldoa12 [01 00 00 00]
0x42400: ldoa14 [01 00 00 00]
0x42500: ldoa15 [01 00 00 00]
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
    # Distinct SMPS and LDO vectors. Slots use one-based names and dependencies.
    store(0x14960, 0x80818060)
    store(0x14994, 0x80818070, 0x80818080, 0x80818090, 0x808180A0, 0x808180B0)
    store(0x80818060, 0x80810700)
    store(0x80818070, 0x80810800)
    store(0x80818080, 0x80810900)
    store(0x80818090, 0x80810A00)
    store(0x808180A0, 0x80810C00)
    store(0x808180B0, 0x80810D00)
    store(0x80810760, 0x1A1, 0x07080708)
    store(0x80810780, 0x181, 0x07F80720)
    store(0x80810D20, name(10, "smpa4"), 0, name(11, "smpa5"))
    store(0x80810C50, 0, 0x80810E00, 4, 0)
    for index, slot in enumerate((7, 12, 14, 15)):
        row = 0x80810900 + 8 * slot
        store(row, name(12 + index, f"ldoa{slot}"))
        store(0x80810800 + 16 * slot, 0x80810D28)
        store(0x80810E00 + 4 * index, row)
        store(
            0x80810A00 + 32 * (slot - 1),
            1,
            (0x070806A8, 0x07080708, 0x07580672, 0x07080708)[index],
        )
    store(0x80810B60, 0x6101, 0x07080708)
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

    def test_supply_mutations(self):
        for addr, value in (
            (0x80810C50, 0x80810338),  # parent unexpectedly depends on clock
            (0x80810E04, 0x80810938),  # repeated sibling
            (0x808108C0, 0x80810D20),  # L12A names S4A
            (0x80810B60, 0x6121),  # minimum enable bit asserted
            (0x80810B64, 0x070806A8),  # lower voltage minimum
            (0x80810780, 0x1A1),  # S5A minimum enable bit asserted
            (0x80810784, 0x07080708),  # S4A voltage range on S5A
        ):
            with self.subTest(addr=hex(addr)), self.assertRaises(ValueError):
                data, store = fixture()
                store(addr, value)
                check_tables(data)

    def test_database_mutations(self):
        for data in (
            DB.replace(b"0x40600", b"0x40700", 1),
            DB.replace(b"0x40100", b"0x40000", 1),
            DB.replace(b"0x42300", b"0x42400"),
            DB.replace(b"ldoa12", b"ldoa13"),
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

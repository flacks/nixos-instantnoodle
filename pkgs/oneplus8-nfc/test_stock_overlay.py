"""Synthetic DTBO tables. No stock files are needed to run these tests."""

import struct
import subprocess
import unittest
from unittest.mock import patch

from stock_overlay import PROJECTS, locate, sha


def overlay(project, *, name=None, ven=83, rate=400000):
    nfc, slider, _ = PROJECTS[project]
    source = f"""
/dts-v1/;
/ {{
    model = "Qualcomm Technologies, Inc. kona MTP {name or project}";
    oplus,dtsi_no = <{project}>;
    fragment@{nfc} {{
        __overlay__ {{
            nq@28 {{
                compatible = "qcom,nq-nci";
                reg = <0x28>;
                qcom,nq-ven = <0xffffffff {ven} 0>;
                qcom,nq-irq = <0xffffffff 111 0>;
                qcom,nq-clkreq = <0xffffffff 7 0>;
                qcom,nq-firm = <0xffffffff 110 0>;
            }};
        }};
    }};
    fragment@{slider} {{
        __overlay__ {{
            qcom,clk-freq-out = <{rate}>;
        }};
    }};
}};
"""
    return subprocess.run(
        ["dtc", "-I", "dts", "-O", "dtb"],
        input=source.encode(),
        check=True,
        capture_output=True,
    ).stdout


def table(*payloads):
    cursor = 32 * (1 + len(payloads))
    records = []
    for data in payloads:
        records.append(struct.pack(">II24x", len(data), cursor))
        cursor += len(data)
    header = struct.pack(">8I", 0xD7B7AB1E, cursor, 32, 32, len(payloads), 32, 4096, 0)
    return header + b"".join(records) + b"".join(payloads)


class StockOverlay(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.first = overlay(19821)
        cls.second = overlay(19855)

    def setUp(self):
        reviewed = {
            project: (*PROJECTS[project][:2], sha(data))
            for project, data in [(19821, self.first), (19855, self.second)]
        }
        fixture = patch.dict(PROJECTS, reviewed)
        fixture.start()
        self.addCleanup(fixture.stop)

    def reject(self, data, message):
        with self.assertRaisesRegex(ValueError, message):
            locate(data, sha(data), 19821)

    def test_order_and_whole_image(self):
        for a, b in [(self.first, self.second), (self.second, self.first)]:
            data = table(a, b)
            padded = data + b"partition tail"
            self.assertEqual(locate(padded, sha(padded), 19821), int(a != self.first))
            self.assertEqual(locate(data, sha(data), 19855), int(a != self.second))
            with self.assertRaisesRegex(ValueError, "digest mismatch"):
                locate(padded, sha(data), 19821)

    def test_identity(self):
        self.reject(table(self.second), "missing")
        self.reject(table(self.first, self.first), "Ambiguous")
        for bad in [overlay(19855, name=19821), overlay(19821, name=19855)]:
            self.reject(table(self.first, bad), "Conflicting")

    def test_wiring_and_review(self):
        self.reject(table(overlay(19821, ven=6)), "ven wiring")
        self.reject(table(overlay(19821, rate=100000)), "bus rate")
        self.reject(table(self.first.replace(b"nq@28", b"nq@29")), "controller")
        # Alter only the FDT boot CPU field, leaving the selected properties intact.
        modified = bytearray(self.first)
        modified[31] ^= 1
        self.reject(table(modified), "Unreviewed")

    def test_table_integrity_including_entries_after_match(self):
        data = table(self.first, self.second)
        self.reject(data[:30], "size")
        self.reject(data[:-1], "bounds")
        self.reject(table(self.first, self.second[:-1]), "FDT")
        for offset in (0, 8, 12, 16, 20, 24, 28, 32, 36, 40, 64, 68, 72):
            with self.subTest(offset=offset):
                bad = bytearray(data)
                bad[offset] ^= 1
                self.reject(bad, "DTBO")
        self.reject(table(self.first, self.second + b"x"), "FDT")
        extra = bytearray(data + b"x")
        struct.pack_into(">I", extra, 4, len(extra))
        self.reject(extra, "Unaccounted")


if __name__ == "__main__":
    unittest.main()

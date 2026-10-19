"""Exercise identity separation, preservation and management-protocol failures."""
import importlib.util
from pathlib import Path
import struct
import unittest

spec = importlib.util.spec_from_file_location(
    "bt_address", Path(__file__).resolve().parents[1] / "bluetooth-address.py"
)
bt = importlib.util.module_from_spec(spec)
spec.loader.exec_module(bt)


def reply(opcode, data=b"", status=0, index=0):
    payload = struct.pack("<HB", opcode, status) + data
    return struct.pack("<HHH", 1, index, len(payload)) + payload


class Socket:
    def __init__(self, replies):
        self.replies = iter(replies)
        self.sent = []

    def send(self, packet):
        self.sent.append(packet)
        return len(packet)

    def recv(self, size):
        return next(self.replies)

    def settimeout(self, timeout):
        pass


class AddressTests(unittest.TestCase):
    def test_stable_and_device_local(self):
        a = bt.local_address("1" * 32)
        self.assertEqual(a, bt.local_address("1" * 32))
        self.assertNotEqual(a, bt.local_address("2" * 32))
        self.assertEqual(a[0] & 3, 2)
        for invalid in ("", "uninitialized", "0" * 32, "g" * 32, "1" * 31):
            with self.assertRaises(ValueError):
                bt.local_address(invalid)

    def test_preserves_configured_address(self):
        sock = Socket([reply(4, b"\x01\x02\x03\x04\x05\x06")])
        self.assertFalse(bt.configure(sock, 0, "unused"))
        self.assertEqual(len(sock.sent), 1)

    def test_only_missing_address_is_configured_and_read_back(self):
        address = bt.local_address("1" * 32)
        sock = Socket([
            reply(4, status=0x11), reply(0x37, struct.pack("<HII", 29, 2, 2)),
            reply(0x39, b"\0" * 4), reply(4, address[::-1]),
        ])
        self.assertTrue(bt.configure(sock, 0, "1" * 32))
        self.assertEqual(sock.sent[2], struct.pack("<HHH", 0x39, 0, 6) + address[::-1])

    def test_extra_configuration_requirement_prevents_write(self):
        sock = Socket([reply(4, status=0x11), reply(0x37, struct.pack("<HII", 29, 3, 3))])
        with self.assertRaises(RuntimeError):
            bt.configure(sock, 0, "1" * 32)
        self.assertEqual(len(sock.sent), 2)

    def test_rejected_write_and_bad_readback_fail(self):
        for tail in ([reply(0x39, status=0x0B)], [reply(0x39, b"\0" * 4), reply(4, b"wrong!")]):
            sock = Socket([reply(4, status=0x11), reply(0x37, struct.pack("<HII", 29, 2, 2)), *tail])
            with self.assertRaises(RuntimeError):
                bt.configure(sock, 0, "1" * 32)

    def test_truncation_fails(self):
        for packet in (b"", b"\1\0", struct.pack("<HHH", 1, 0, 3), reply(4)[:-1]):
            with self.assertRaises(RuntimeError):
                bt.command(Socket([packet]), 4, 0)

    def test_unrelated_events_and_status_layout(self):
        status = struct.pack("<HHHHB", 2, 0, 3, 4, 0x11)
        sock = Socket([reply(4, index=1), reply(5), status])
        self.assertEqual(bt.command(sock, 4, 0), (0x11, b""))

    def test_zero_send_result_still_consumes_status(self):
        sock = Socket([struct.pack("<HHHHB", 2, 0, 3, 4, 0x11)])
        sock.send = lambda packet: 0
        self.assertEqual(bt.command(sock, 4, 0), (0x11, b""))


if __name__ == "__main__":
    unittest.main()

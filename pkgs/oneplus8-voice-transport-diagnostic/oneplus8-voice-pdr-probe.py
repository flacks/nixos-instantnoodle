#!/usr/bin/env python3
"""Query actual audio service location/state with a temporary listener."""

import ctypes
import json
import os
import select
import struct
import subprocess
import time
from pathlib import Path

LIB = "@libqrtr@"
STATES = {
    0x0FFFFFFF: "down",
    0x1FFFFFFF: "up",
    0x2FFFFFFF: "early down",
    0x7FFFFFFF: "uninitialized",
}
PATH = b"msm/adsp/audio_pd/avs/audio"


def tlv(kind, data):
    return struct.pack("<BH", kind, len(data)) + data


def parse(raw):
    if len(raw) < 7:
        raise ValueError("Short QMI header")
    kind, txn, message, size = struct.unpack_from("<BHHH", raw)
    if size != len(raw) - 7:
        raise ValueError("QMI size mismatch")
    values = {}
    off = 7
    while off < len(raw):
        if len(raw) - off < 3:
            raise ValueError("Short TLV header")
        tag, length = struct.unpack_from("<BH", raw, off)
        off += 3
        if tag in values or off + length > len(raw):
            raise ValueError("Invalid or duplicate TLV")
        values[tag] = raw[off : off + length]
        off += length
    return kind, txn, message, values


def domains(data):
    if not data or data[0] > 32:
        raise ValueError("Invalid domain count")
    out = []
    off = 1
    for _ in range(data[0]):
        if off >= len(data):
            raise ValueError("Missing domain entry")
        length = data[off]
        off += 1
        if not 1 <= length <= 64 or off + length + 9 > len(data):
            raise ValueError("Invalid domain entry")
        name = data[off : off + length].decode("ascii")
        off += length
        instance, valid, _value = struct.unpack_from("<IBI", data, off)
        off += 9
        if valid not in (0, 1):
            raise ValueError("Invalid service data")
        out.append(
            {"domain": name, "instance": instance, "service_data_valid": bool(valid)}
        )
    if off != len(data):
        raise ValueError("Trailing domain bytes")
    return out


class QRTR:
    def __init__(self):
        self.lib = ctypes.CDLL(LIB, use_errno=True)
        self.lib.qrtr_open.argtypes = [ctypes.c_int]
        self.lib.qrtr_close.argtypes = [ctypes.c_int]
        self.lib.qrtr_close.restype = None
        self.lib.qrtr_sendto.argtypes = [
            ctypes.c_int,
            ctypes.c_uint32,
            ctypes.c_uint32,
            ctypes.c_void_p,
            ctypes.c_uint,
        ]
        self.lib.qrtr_recvfrom.argtypes = [
            ctypes.c_int,
            ctypes.c_void_p,
            ctypes.c_uint,
            ctypes.POINTER(ctypes.c_uint32),
            ctypes.POINTER(ctypes.c_uint32),
        ]
        self.fd = self.lib.qrtr_open(0)
        if self.fd < 0:
            raise OSError(ctypes.get_errno(), "QRTR open failed")
        self.txn = 0

    def query(self, peer, message, payload):
        self.txn += 1
        raw = struct.pack("<BHHH", 0, self.txn, message, len(payload)) + payload
        if self.lib.qrtr_sendto(self.fd, *peer, raw, len(raw)) < 0:
            raise RuntimeError("QMI send failed")
        deadline = time.monotonic() + 3
        while time.monotonic() < deadline:
            if not select.select(
                [self.fd], [], [], max(0, deadline - time.monotonic())
            )[0]:
                break
            buf = ctypes.create_string_buffer(4096)
            node, port = ctypes.c_uint32(), ctypes.c_uint32()
            n = self.lib.qrtr_recvfrom(
                self.fd, buf, 4096, ctypes.byref(node), ctypes.byref(port)
            )
            if n < 0:
                raise RuntimeError("QMI receive failed")
            if (node.value, port.value) != peer:
                continue
            kind, txn, received_message, values = parse(buf.raw[:n])
            if kind != 2 or txn != self.txn or received_message != message:
                raise ValueError("Unexpected QMI response")
            if values.get(2) != bytes(4):
                raise RuntimeError("QMI request rejected")
            return values
        raise RuntimeError("QMI response timeout")

    def close(self):
        self.lib.qrtr_close(self.fd)


def main():
    out = Path("/run/oneplus8-voice-pdr-probe.json")
    assert os.geteuid() == 0 and not out.exists()
    boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    assert boot == os.environ["ONEPLUS8_EXPECTED_BOOT"]
    assert (
        b"oneplus,instantnoodle\0" in Path("/proc/device-tree/compatible").read_bytes()
    )
    lookup = subprocess.check_output(["qrtr-lookup"], text=True, timeout=5)
    servers = []
    for line in lookup.splitlines()[1:]:
        try:
            servers.append(tuple(map(int, line.split()[:5])))
        except ValueError:
            continue
    locator = [(n, p) for s, v, i, n, p in servers if (s, v, i, n) == (64, 1, 1, 1)]
    notifier = [(n, p) for s, v, i, n, p in servers if (s, v, i, n) == (66, 1, 74, 5)]
    assert len(locator) == len(notifier) == 1
    result = {
        "boot": boot,
        "started": time.time(),
        "locator": locator[0],
        "notifier": notifier[0],
    }
    conn = QRTR()
    registered = False
    try:
        response = conn.query(locator[0], 0x21, tlv(1, b"avs/audio"))
        result["domains"] = domains(response[0x12])
        assert result["domains"] == [
            {"domain": "msm/adsp/audio_pd", "instance": 74, "service_data_valid": False}
        ]
        registered = True
        response = conn.query(notifier[0], 0x20, tlv(1, b"\x01") + tlv(2, PATH))
        state = struct.unpack("<I", response[0x10])[0]
        result["state"] = STATES[state]
        result["phase"] = "queried actual audio state"
    except (AssertionError, KeyError, ValueError, RuntimeError, OSError) as error:
        result["phase"] = "stopped"
        result["error_type"] = type(error).__name__
        result["error"] = str(error)
    finally:
        if registered:
            try:
                conn.query(notifier[0], 0x20, tlv(1, b"\x00") + tlv(2, PATH))
                result["listener_removed"] = True
            except (ValueError, RuntimeError, OSError):
                result["listener_removed"] = False
        conn.close()
        result["socket_closed"] = True
        result["finished"] = time.time()
        out.write_text(json.dumps(result, indent=2) + "\n")
        out.chmod(0o600)
    print(json.dumps(result, indent=2))


if __name__ == "__main__":
    main()

"""Bounded SSCTL-v2 failure queries and acknowledged shutdown requests."""

import ctypes
import hashlib
import importlib.util
import re
from pathlib import Path
import select
import struct
import time

RECEIVE_SIZE = 4096
PROBE = Path(__file__).with_name("oneplus8-voice-pdr-probe.py")
module_spec = importlib.util.spec_from_file_location("pdr_probe", PROBE)
probe = importlib.util.module_from_spec(module_spec)
module_spec.loader.exec_module(probe)


class Connection:
    def __init__(self):
        self.socket = probe.QRTR()

    def send(self, peer, raw):
        if self.socket.lib.qrtr_sendto(self.socket.fd, *peer, raw, len(raw)) < 0:
            raise OSError(ctypes.get_errno(), "SSCTL send failed; do not retry")

    def wait(self, seconds):
        return bool(select.select([self.socket.fd], [], [], seconds)[0])

    def receive(self):
        raw = ctypes.create_string_buffer(RECEIVE_SIZE)
        node, port = ctypes.c_uint32(), ctypes.c_uint32()
        size = self.socket.lib.qrtr_recvfrom(
            self.socket.fd, raw, RECEIVE_SIZE, ctypes.byref(node), ctypes.byref(port)
        )
        if size < 0:
            raise OSError(ctypes.get_errno(), "SSCTL receive failed")
        return (node.value, port.value), raw.raw[:size]

    def close(self):
        self.socket.close()


def discover(lookup):
    peers = []
    for line in lookup.splitlines():
        values = line.split()
        if len(values) < 5 or not all(value.isdecimal() for value in values[:5]):
            continue
        service, version, instance, node, port = map(int, values[:5])
        if (service, version, instance, node) == (0x2B, 2, 0x10, 2):
            if not 0 < port < 0xFFFFFFFE:
                raise ValueError("Invalid SSCTL port")
            peers.append((node, port))
    if len(peers) != 1:
        raise ValueError("Expected exactly one modem SSCTL-v2 service")
    return peers[0]


def failure_summary(conn, peer, guard, clock=time.monotonic, *, stop_at=None):
    """Query SSCTL once on a fresh connection. Never return raw failure data."""
    node, port = peer
    if node != 2 or not 0 < port < 0xFFFFFFFE:
        raise ValueError("Invalid modem SSCTL peer")
    guard()
    now = clock()
    deadline = now + 5
    if stop_at is not None:
        if not now < stop_at:
            raise TimeoutError("SSCTL observation window closed")
        deadline = min(deadline, stop_at)
    conn.send(peer, struct.pack("<BHHH", 0, 2, 0x22, 0))
    while True:
        remaining = deadline - clock()
        if remaining <= 0 or not conn.wait(remaining):
            raise TimeoutError("No SSCTL failure response")
        sender, raw = conn.receive()
        if clock() >= deadline:
            raise TimeoutError("Late SSCTL failure response")
        if sender != peer:
            continue
        # A full receive buffer cannot rule out a truncated datagram.
        if len(raw) >= RECEIVE_SIZE:
            raise ValueError("Oversized SSCTL failure response")
        kind, txn, message, values = probe.parse(raw)
        if (
            (kind, txn, message) != (2, 2, 0x22)
            or not values.keys() <= {2, 0x10, 0x11}
            or values.get(2) != bytes(4)
        ):
            raise ValueError("Invalid SSCTL failure response")
        # The optional 0x11 field is private and outside this comparison.
        reason = values.get(0x10, b"")
        if not reason:
            return {"reason_bytes": 0}
        return {
            "reason_bytes": len(reason),
            "sha256": hashlib.sha256(reason).hexdigest(),
            "syserr": b"SYSERR" in reason,
            "d3cold": bool(re.search(rb"d3\s*cold", reason, re.I)),
        }


def request_shutdown(conn, peer, guard, record, clock=time.monotonic):
    assert peer[0] == 2 and 0 < peer[1] < 0xFFFFFFFE
    guard()
    deadline = clock() + 10
    # Stock sysmon_send_shutdown: empty request 0x21, transaction 1.
    conn.send(peer, struct.pack("<BHHH", 0, 1, 0x21, 0))
    record("SSCTL shutdown sent once")
    response = ready = False
    while not (response and ready):
        remaining = deadline - clock()
        if remaining <= 0 or not conn.wait(remaining):
            raise TimeoutError("SSCTL shutdown not fully acknowledged; keep transport")
        sender, raw = conn.receive()
        if sender != peer:
            continue
        kind, transaction, message, values = probe.parse(raw)
        if message != 0x21:
            raise ValueError("Unexpected SSCTL message")
        if kind == 2:
            if (
                transaction != 1
                or response
                or set(values) != {2}
                or len(values[2]) != 4
            ):
                raise ValueError("Invalid SSCTL shutdown response")
            result, error = struct.unpack("<HH", values[2])
            record("SSCTL response", result=result, error=error)
            if result or error:
                raise RuntimeError("SSCTL shutdown rejected; keep transport")
            response = True
        elif kind == 4:
            if ready or values:
                raise ValueError("Invalid SSCTL shutdown-ready indication")
            ready = True
            record("SSCTL shutdown-ready indication received")
        else:
            raise ValueError("Unexpected SSCTL packet type")
    record("SSCTL response and ready indication both acknowledged")

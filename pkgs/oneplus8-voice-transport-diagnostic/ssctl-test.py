"""Exercise the actual SSCTL request body with timed protocol fixtures."""

import importlib.util
from pathlib import Path
import struct

module_spec = importlib.util.spec_from_file_location(
    "ssctl", Path(__file__).with_name("oneplus8-modem-ssctl.py")
)
ssctl = importlib.util.module_from_spec(module_spec)
module_spec.loader.exec_module(ssctl)
PEER = (2, 77)


def packet(kind, transaction=1, message=0x21, body=b""):
    return struct.pack("<BHHH", kind, transaction, message, len(body)) + body


def response(result=0, error=0, transaction=1):
    return packet(2, transaction, body=struct.pack("<BHHH", 2, 4, result, error))


READY = packet(4, 0)
OK = response()


class Connection:
    def __init__(self, packets):
        self.packets = list(packets)
        self.sent = []
        self.clock = 0

    def send(self, peer, raw):
        self.sent.append((peer, raw))

    def wait(self, seconds):
        self.clock += 0.1 if self.packets else seconds
        return bool(self.packets)

    def receive(self):
        return self.packets.pop(0)


cases = {
    "response then indication": ([OK, READY], True),
    "indication then response": ([READY, OK], True),
    "missing indication": ([OK], False),
    "missing response": ([READY], False),
    "no response": ([], False),
    "rejected": ([response(1, 3), READY], False),
    "wrong transaction": ([response(transaction=2), READY], False),
    "wrong message": ([packet(2, message=0x22), READY], False),
    "duplicate response": ([OK, OK, READY], False),
    "duplicate indication": ([READY, READY, OK], False),
    "truncated": ([OK[:-1], READY], False),
    "invalid ready": ([OK, packet(4, body=b"\x02\x04\x00" + bytes(4))], False),
    "unrelated sender": ([((1, 77), OK), OK, READY], True),
}
for name, (packets, expected) in cases.items():
    conn = Connection(
        [(PEER, raw) if isinstance(raw, bytes) else raw for raw in packets]
    )
    events = []
    accepted = False
    try:
        ssctl.request_shutdown(
            conn,
            PEER,
            lambda: None,
            lambda phase, **fields: events.append((phase, fields)),
            clock=lambda: conn.clock,
        )
        accepted = True
    except (ValueError, RuntimeError, TimeoutError):
        pass
    assert accepted == expected, name
    assert conn.sent == [(PEER, struct.pack("<BHHH", 0, 1, 0x21, 0))], name
    assert (
        bool(
            events
            and events[-1][0] == "SSCTL response and ready indication both acknowledged"
        )
        == expected
    ), name

conn = Connection([])
try:
    ssctl.request_shutdown(
        conn,
        PEER,
        lambda: (_ for _ in ()).throw(RuntimeError("changed boot")),
        lambda *args, **kwargs: None,
    )
except RuntimeError:
    pass
assert not conn.sent
assert (
    ssctl.discover(
        "Service Version Instance Node Port\n43 2 16 2 77 ssctl\n43 2 74 5 3 adsp"
    )
    == PEER
)
for listing in ("", "43 1 16 2 77", "43 2 16 1 77", "43 2 16 2 77\n43 2 16 2 78"):
    try:
        ssctl.discover(listing)
    except ValueError:
        continue
    raise AssertionError("Unqualified SSCTL service accepted")
print("PASS: 14 actual shutdown cases and five exact-service discovery fixtures")

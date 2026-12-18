"""Exercise the actual SSCTL request body with timed protocol fixtures."""

import hashlib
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


def reason_packet(value=b"", *, transaction=2, result=0, extra=b""):
    body = struct.pack("<BHHH", 2, 4, result, 0)
    if value is not None:
        body += ssctl.probe.tlv(0x10, value)
    return packet(2, transaction, 0x22, body + extra)


def query(packets):
    conn = Connection(packets)
    try:
        return ssctl.failure_summary(conn, PEER, lambda: None, clock=lambda: conn.clock)
    finally:
        assert conn.sent == [(PEER, packet(0, 2, 0x22))]


sample = b"unexpected D3 cold pending SYSERR"
reply = reason_packet(sample, extra=ssctl.probe.tlv(0x11, b"private"))
summary = query([((5, 77), OK), (PEER, reply)])
assert summary == {
    "reason_bytes": len(sample),
    "sha256": hashlib.sha256(sample).hexdigest(),
    "syserr": True,
    "d3cold": True,
}
assert query([(PEER, reason_packet(sample))]) == summary
for reason in (None, b""):
    assert query([(PEER, reason_packet(reason))]) == {"reason_bytes": 0}
for reason, flags in [
    (b"d3COLD", (False, True)),
    (b"SYSERR", (True, False)),
    (b"D3hot", (False, False)),
    (b"D3\xffcold", (False, False)),
]:
    report = query([(PEER, reason_packet(reason))])
    assert (report["syserr"], report["d3cold"]) == flags

for raw in (
    OK,
    READY,
    reply[:-1],
    reply + b"x",
    packet(2, 2, 0x22),
    packet(4, 2, 0x22, reply[7:]),
    packet(2, 2, 0x21, reply[7:]),
    packet(2, 2, 0x22, ssctl.probe.tlv(2, struct.pack("<HH", 0, 1))),
    reason_packet(extra=ssctl.probe.tlv(2, bytes(4))),
    packet(2, 2, 0x22, ssctl.probe.tlv(2, b"\0\0")),
    reason_packet(transaction=1),
    reason_packet(result=1),
    reason_packet(extra=ssctl.probe.tlv(0x10, sample)),
    reason_packet(extra=ssctl.probe.tlv(0x12, b"unknown")),
    reason_packet(b"x" * (ssctl.RECEIVE_SIZE - 17)),
):
    try:
        query([(PEER, raw)])
    except ValueError:
        continue
    raise AssertionError("Invalid failure report accepted")

for packets in ([], [((2, 78), reply)] * 64):
    try:
        query(packets)
    except TimeoutError:
        continue
    raise AssertionError("Missing response accepted")

for peer in ((5, 77), (2, 0), (2, 0xFFFFFFFE), (2, -1), PEER):
    conn = Connection([])
    try:
        ssctl.failure_summary(
            conn, peer, lambda: (_ for _ in ()).throw(RuntimeError("state changed"))
        )
    except (ValueError, RuntimeError) as exc:
        assert isinstance(exc, RuntimeError) == (peer == PEER)
    else:
        raise AssertionError("Unqualified request")
    assert not conn.sent
print("PASS: one read-only SSCTL request, redaction, source, framing and deadline")


# Reserve time before the independent provider timeout. Even a delayed
# guard, unrelated traffic or a reply queued at the boundary must not
# renew this budget.
def timed_query(conn, stop_at, guard=lambda: None):
    return ssctl.failure_summary(
        conn, PEER, guard, clock=lambda: conn.clock, stop_at=stop_at
    )


conn = Connection([(PEER, reply)])
assert timed_query(conn, 0.2) == summary
assert conn.sent == [(PEER, packet(0, 2, 0x22))]
for stop, delay, packets, sends in [
    (0, 0, [(PEER, reply)], 0),
    (1, 1, [(PEER, reply)], 0),
    (0.1, 0, [(PEER, reply)], 1),
    (0.15, 0, [((5, 77), reply), (PEER, reply)], 1),
    (2, 0, [], 1),
    (50, 0, [], 1),
]:
    conn = Connection(packets)
    try:
        timed_query(conn, stop, lambda: setattr(conn, "clock", delay))
    except TimeoutError:
        pass
    else:
        raise AssertionError("Late failure response accepted")
    assert conn.sent == [(PEER, packet(0, 2, 0x22))] * sends
    if not packets:
        assert conn.clock == min(stop, 5)
print("PASS: monotonic cutoff before send and at receipt, five-second maximum")

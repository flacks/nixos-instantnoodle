#!/usr/bin/env python3
"""Exercise actual APR framing and targeted announcement validation."""

import ast
import json
import struct
from pathlib import Path
from types import SimpleNamespace

source = Path(__file__).with_name("oneplus8-voice-apr-relay.py").read_text()
functions = [
    n
    for n in ast.parse(source).body
    if isinstance(n, ast.FunctionDef)
    and n.name in ("header", "announcement", "select_upstream")
]
ns = {
    "json": json,
    "struct": struct,
    "MAX_PACKET": 8192,
    "SERVICE": 4101,
    "VERSION": 2,
    "PEER_NODE": 5,
    "pdr": SimpleNamespace(CTRL=0xFFFFFFFE),
}
exec(  # noqa: S102 - test only the actual local pure validation functions
    compile(ast.Module(body=functions, type_ignores=[]), "<relay guards>", "exec"), ns
)
for port in (9, 10):
    assert ns["select_upstream"]([(4101, 2, 0, 5, port)]) == (5, port)
invalid_servers = [
    [],
    [(4101, 1, 0, 5, 10)],
    [(4101, 2, 1, 5, 10)],
    [(4101, 2, 0, 3, 10)],
    [(4101, 2, 0, 5, 0)],
    [(4101, 2, 0, 5, 0xFFFFFFFE)],
    [(4101, 2, 0, 5, 9), (4101, 2, 0, 5, 10)],
    [(4101, 2, 0, 5, 10), (4101, 2, 0, 3, 10)],
]
for rows in invalid_servers:
    try:
        ns["select_upstream"](rows)
    except RuntimeError:
        pass
    else:
        raise AssertionError("Accepted absent, ambiguous or foreign APR endpoint")
handshake = bytearray(100)
struct.pack_into("<I", handshake, 16, 0x12345678)
assert ns["header"](handshake) == {
    "bytes": 100,
    "kind": "transport handshake",
    "opcode": "0x12345678",
}
# A second advertisement reuses a nonzero allocation; these are not APR
# length/version fields in the special transport greeting.
for fields, size in ((0x81, 68), (0x281, 32), (0xFFFF, 0xFFFF)):
    reused = bytearray(handshake)
    struct.pack_into("<HH", reused, 0, fields, size)
    assert ns["header"](reused)["kind"] == "transport handshake"
for offset, value in ((5, 8), (16, 0x12345679)):
    bad = bytearray(handshake)
    struct.pack_into("<I", bad, offset, value)
    try:
        ns["header"](bad)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted malformed transport handshake")
for bad in (handshake[:-1], handshake + b"x"):
    try:
        ns["header"](bad)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted wrong handshake length")
for size in (20, 32, 100, 8192):
    raw = struct.pack(
        "<HHBBHBBHII", 0x50, size, 3, 2, 0, 4, 4, 0, 0x12345678, 0x1333C
    ) + b"x" * (size - 20)
    result = ns["header"](raw)
    assert result["bytes"] == size and result["opcode"] == "0x1333c"
    assert "token" not in result and "payload" not in result
    malformed = [raw[:19], raw[:-1], raw + b"x"]
    for off, replacement in ((0, 0x51), (0, 0x40), (1, 4), (5, 8), (9, 8)):
        bad = bytearray(raw)
        bad[off] = replacement
        malformed.append(bytes(bad))
    for bad in malformed:
        try:
            ns["header"](bad)
        except ValueError:
            pass
        else:
            raise AssertionError("Accepted malformed APR frame")
for size in (32, 64, 8192):
    raw = struct.pack(
        "<HHBBHBBHII", 0x281, size, 3, 2, 0, 4, 4, 0, 0xDEADBEEF, 0x1333C
    ) + bytes(size - 20)
    result = ns["header"](raw)
    assert result["bytes"] == size and result["header_bytes"] == 32
    assert result["opcode"] == "0x1333c"
    for fields in (0x282, 0x271, 0x291):
        bad = bytearray(raw)
        struct.pack_into("<H", bad, 0, fields)
        try:
            ns["header"](bad)
        except ValueError:
            pass
        else:
            raise AssertionError("Accepted unknown extended APR framing")
for kind in (4, 5):
    assert struct.unpack("<IIIII", ns["announcement"](kind, (1, 16430))) == (
        kind,
        4101,
        2,
        1,
        16430,
    )
for kind, address in [(1, (1, 16430)), (4, (5, 9)), (4, (1, 9))]:
    try:
        ns["announcement"](kind, address)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted foreign announcement")
print("APR framing, payload exclusion and announcement ownership pass")

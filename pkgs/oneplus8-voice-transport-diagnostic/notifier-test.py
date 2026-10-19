#!/usr/bin/env python3
"""Check notifier framing and attribution without opening a QRTR socket."""

import ast
import importlib.util
import struct
from pathlib import Path

root = Path(__file__).parent
spec = importlib.util.spec_from_file_location(
    "probe", root / "oneplus8-voice-pdr-probe.py"
)
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)
functions = [
    node
    for node in ast.parse(
        (root / "oneplus8-voice-pdr-direct-relay.py").read_text()
    ).body
    if isinstance(node, ast.FunctionDef)
    and node.name in ("validate_request", "validate_response")
]
namespace = {
    "probe": probe,
    "struct": struct,
    "PATHS": {probe.PATH, b"msm/adsp/audio_pd"},
}
exec(
    compile(ast.Module(body=functions, type_ignores=[]), "<notifier guards>", "exec"),
    namespace,
)


def message(kind, transaction, operation, body):
    return struct.pack("<BHHH", kind, transaction, operation, len(body)) + body


listen = probe.tlv(1, b"\1") + probe.tlv(2, probe.PATH)
request = message(0, 7, 0x20, listen)
assert namespace["validate_request"](request) == (7, 0x20)
for state, name in probe.STATES.items():
    response = message(
        2, 7, 0x20, probe.tlv(2, bytes(4)) + probe.tlv(16, struct.pack("<I", state))
    )
    assert namespace["validate_response"](response, {7: 0x20}) == (2, 7, 0x20, name)

for invalid in (
    request[:-1],
    request + b"x",
    message(0, 0, 0x20, listen),
    message(0, 7, 0x20, probe.tlv(1, b"\1") + probe.tlv(2, b"unrelated/service")),
    message(0, 7, 0x20, listen + probe.tlv(1, b"\1")),
    message(0, 7, 0x23, probe.tlv(1, probe.PATH) + probe.tlv(2, b"x")),
):
    try:
        namespace["validate_request"](invalid)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted malformed or unrelated notifier request")

response = message(2, 7, 0x20, probe.tlv(2, bytes(4)))
for pending in ({}, {8: 0x20}, {7: 0x23}):
    try:
        namespace["validate_response"](response, pending)
    except ValueError:
        pass
    else:
        raise AssertionError("Accepted unattributed notifier response")

print("Notifier framing, state preservation and response attribution pass")

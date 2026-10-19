#!/usr/bin/env python3
"""Bounded audio service notifier relay to the external modem only.

Advertise only to SDX55 gateway node 2, never the local name server. Forward
validated listen/ack traffic to the real ADSP notifier; never manufacture UP.
"""

import argparse
import ctypes
import importlib.util
import json
import os
import re
import select
import signal
import socket
import struct
import time
from pathlib import Path

import lifetime

spec = importlib.util.spec_from_file_location(
    "probe", Path(__file__).with_name("oneplus8-voice-pdr-probe.py")
)
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)
CTRL = 0xFFFFFFFE
PEER = (5, 3)
TARGETS = (2,)
PATHS = {probe.PATH, b"msm/adsp/audio_pd"}


def validate_request(raw):
    kind, txn, message, values = probe.parse(raw)
    if kind != 0 or txn == 0:
        raise ValueError("Not a request")
    if message == 0x20:
        if (
            set(values) != {1, 2}
            or values[1] not in (b"\0", b"\1")
            or values[2] not in PATHS
        ):
            raise ValueError("Unsupported listener request")
    elif message == 0x23:
        if set(values) != {1, 2} or values[1] not in PATHS or len(values[2]) != 2:
            raise ValueError("Unsupported acknowledgment")
    else:
        raise ValueError("Unsupported operation")
    return txn, message


def validate_response(raw, pending):
    kind, txn, message, values = probe.parse(raw)
    state = None
    if kind == 2:
        if pending.get(txn) != message or message not in (0x20, 0x23):
            raise ValueError("Unattributed response")
        if set(values) - {2, 16} or len(values.get(2, b"")) != 4:
            raise ValueError("Invalid response fields")
        if 16 in values:
            if message != 0x20 or len(values[16]) != 4:
                raise ValueError("Invalid current state")
            state = probe.STATES[struct.unpack("<I", values[16])[0]]
    elif kind == 4 and message == 0x22:
        if (
            set(values) != {1, 2, 3}
            or values[2] not in PATHS
            or len(values[1]) != 4
            or len(values[3]) != 2
        ):
            raise ValueError("Unsupported state indication")
        state = probe.STATES[struct.unpack("<I", values[1])[0]]
    else:
        raise ValueError("Unexpected response type")
    return kind, txn, message, state


def send(conn, peer, raw):
    if conn.lib.qrtr_sendto(conn.fd, *peer, raw, len(raw)) < 0:
        raise OSError(ctypes.get_errno(), "QRTR send failed")


def receive(conn):
    buf = ctypes.create_string_buffer(4096)
    node, port = ctypes.c_uint32(), ctypes.c_uint32()
    size = conn.lib.qrtr_recvfrom(
        conn.fd, buf, 4096, ctypes.byref(node), ctypes.byref(port)
    )
    if size < 0:
        raise OSError(ctypes.get_errno(), "QRTR receive failed")
    return (node.value, port.value), buf.raw[:size]


def local_address(conn):
    # Linux's sockaddr_qrtr is u16 family, two padding bytes and two u32s.
    buf = ctypes.create_string_buffer(12)
    size = ctypes.c_uint32(12)
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.getsockname(conn.fd, buf, ctypes.byref(size)) != 0 or size.value != 12:
        raise OSError(ctypes.get_errno(), "QRTR address query failed")
    family, node, port = struct.unpack("<H2xII", buf.raw)
    assert family == socket.AF_QIPCRTR and node == 1 and 16384 <= port < CTRL
    return node, port


def announcement(command, node, port):
    assert command in (4, 5) and node == 1 and 16384 <= port < CTRL
    return struct.pack("<IIIII", command, 66, 1 | (74 << 8), node, port)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--label", default="")
    parser.add_argument("--qualification", type=Path)
    parser.add_argument(
        "--serve",
        action="store_true",
        help="Serve this qualified boot until stopped or invalidated",
    )
    args = parser.parse_args()
    if not re.fullmatch(r"[a-z0-9-]{0,32}", args.label):
        parser.error("invalid label")
    suffix = "-" + args.label if args.label else ""
    output = Path("/run/oneplus8-voice-pdr-direct-relay" + suffix + ".json")
    ready = output.with_suffix(".ready")
    assert os.geteuid() == 0 and not output.exists() and not ready.exists()
    boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    assert boot == os.environ["ONEPLUS8_EXPECTED_BOOT"]
    if args.serve:
        lifetime.check_qualification(args.qualification, boot)
    else:
        wire = json.loads(
            Path("/run/oneplus8-qrtr-announce-wire-test.json").read_text()
        )
        assert wire["boot"] == boot and wire["passed"] and wire["sockets_closed"]
        proof = json.loads(Path("/run/oneplus8-voice-pdr-probe.json").read_text())
        assert proof["boot"] == boot and proof["notifier"] == list(PEER)
        assert (
            proof["state"] == "up"
            and proof["listener_removed"]
            and proof["socket_closed"]
        )
    assert (
        b"oneplus,instantnoodle\0" in Path("/proc/device-tree/compatible").read_bytes()
    )
    conn = probe.QRTR()
    # Bind an ephemeral port before advertising; qrtr_open(0) leaves it unbound.
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.bind(conn.fd, struct.pack("<H2xII", socket.AF_QIPCRTR, 1, 0), 12) != 0:
        conn.close()
        raise OSError(ctypes.get_errno(), "QRTR bind failed")
    address = local_address(conn)
    clients = {}
    announced = []
    watch = None
    stopping = False
    result = {
        "boot": boot,
        "started": time.time(),
        "local": address,
        "upstream": PEER,
        "targets": TARGETS,
        "events": [],
        "cleanup": [],
    }

    writer = lifetime.StatusWriter(output, result, 0.25 if args.serve else 0)
    save = writer.changed

    def stop(signum, frame):
        nonlocal stopping
        stopping = True

    def event(**values):
        lifetime.event(result, values, 128)
        save()

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        if args.serve:
            lifetime.check_mailbox()
            watch = lifetime.EndpointWatch(probe.QRTR, send, receive)
        for node in TARGETS:
            announced.append(node)
            send(conn, (node, CTRL), announcement(4, *address))
        result["phase"] = "relaying real audio state"
        save()
        deadline = time.monotonic() + 600
        while not stopping and (args.serve or time.monotonic() < deadline):
            writer.flush()
            if watch:
                watch.poll()
                lifetime.check_mailbox()
            if any(
                lifetime.pending_expired(c["pending_since"], time.monotonic())
                for c in clients.values()
            ):
                raise RuntimeError("Audio notifier response timed out")
            upstream = {c["conn"].fd: (peer, c) for peer, c in clients.items()}
            fds = select.select([conn.fd, *upstream], [], [], 0.25)[0]
            for fd in fds:
                if fd == conn.fd:
                    peer, raw = receive(conn)
                    if peer[0] not in (2, 3) or peer[1] == CTRL:
                        continue
                    txn, message = validate_request(raw)
                    if peer not in clients:
                        if len(clients) >= 4:
                            raise RuntimeError("Client bound exceeded")
                        clients[peer] = {
                            "conn": probe.QRTR(),
                            "pending": {},
                            "pending_since": {},
                            "paths": set(),
                        }
                    client = clients[peer]
                    if txn in client["pending"] or len(client["pending"]) >= 8:
                        raise ValueError("Duplicate or excess pending request")
                    client["pending"][txn] = message
                    client["pending_since"][txn] = time.monotonic()
                    if message == 0x20:
                        client["paths"].add(probe.parse(raw)[3][2])
                    send(client["conn"], PEER, raw)
                    event(
                        direction="request",
                        node=peer[0],
                        message=message,
                        path=probe.parse(raw)[3][2 if message == 0x20 else 1].decode(
                            "ascii"
                        ),
                    )
                else:
                    peer, client = upstream[fd]
                    source, raw = receive(client["conn"])
                    if source != PEER:
                        continue
                    kind, txn, message, state = validate_response(
                        raw, client["pending"]
                    )
                    send(conn, peer, raw)
                    if kind == 2:
                        del client["pending"][txn]
                        del client["pending_since"][txn]
                    event(
                        direction="response" if kind == 2 else "indication",
                        node=peer[0],
                        message=message,
                        actual_state=state,
                    )
                    if (
                        kind == 2
                        and message == 0x20
                        and state == "up"
                        and probe.parse(raw)[3][2] == bytes(4)
                    ):
                        ready.write_text(
                            "Real ADSP audio UP reply forwarded to modem\n"
                        )
                        ready.chmod(0o600)
        result["phase"] = "relay stopped"
    except (AssertionError, KeyError, ValueError, RuntimeError, OSError) as error:
        result["phase"] = "stopped on error"
        result["error_type"] = type(error).__name__
        result["error"] = str(error)
    finally:
        ready.unlink(missing_ok=True)
        for node in announced:
            try:
                send(conn, (node, CTRL), announcement(5, *address))
                result["cleanup"].append({"node": node, "withdrawal_packet_sent": True})
            except OSError:
                result["cleanup"].append(
                    {"node": node, "withdrawal_packet_sent": False}
                )
        for peer, client in clients.items():
            removed = False
            try:
                # A fresh transaction ID avoids any still-pending client request.
                client["conn"].txn = 65000
                for path in client["paths"]:
                    client["conn"].query(
                        PEER, 0x20, probe.tlv(1, b"\0") + probe.tlv(2, path)
                    )
                removed = True
            except (ValueError, RuntimeError, OSError):
                pass
            finally:
                client["conn"].close()
            result["cleanup"].append(
                {
                    "client_node": peer[0],
                    "listener_removed": removed,
                    "socket_closed": True,
                }
            )
        conn.close()
        if watch:
            watch.close()
        result["finished"] = time.time()
        save(force=True)
    return 1 if result["phase"] == "stopped on error" else 0


if __name__ == "__main__":
    raise SystemExit(main())

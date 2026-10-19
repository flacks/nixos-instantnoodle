#!/usr/bin/env python3
"""Bounded APR relay to the real ADSP endpoint; retain header metadata only."""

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
import subprocess
import time
from pathlib import Path

import lifetime

spec = importlib.util.spec_from_file_location(
    "pdr", Path(__file__).with_name("oneplus8-voice-pdr-direct-relay.py")
)
pdr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(pdr)
SERVICE = 4101
VERSION = 2
PEER_NODE = 5
MAX_PACKET = 8192


def select_upstream(servers):
    """Require one real ADSP APR service; its port is allocated per boot."""
    matches = [row for row in servers if row[:3] == (SERVICE, VERSION, 0)]
    if len(matches) != 1:
        raise RuntimeError("Expected one ADSP APR service")
    node, port = matches[0][3:]
    if node != PEER_NODE or not 0 < port < pdr.CTRL:
        raise RuntimeError("Unexpected ADSP APR endpoint")
    return node, port


def header(raw):
    if not 20 <= len(raw) <= MAX_PACKET:
        raise ValueError("APR packet length")
    (
        fields,
        size,
        source,
        src_domain,
        _src_port,
        dest,
        dst_domain,
        _dst_port,
        _token,
        opcode,
    ) = struct.unpack_from("<HHBBHBBHII", raw)
    # The pinned modem's APR socket worker sends a 100-byte transport
    # greeting with this marker. Its allocator may return previously used APR
    # header fields; the stock ADSP tests the marker before parsing that header.
    # Keep the fixed length and bounded domain, and forward unchanged.
    if len(raw) == 100 and opcode == 0x12345678 and src_domain <= 7:
        return {
            "bytes": len(raw),
            "kind": "transport handshake",
            "opcode": hex(opcode),
        }
    length = ((fields >> 4) & 15) * 4
    version = fields & 15
    if (
        version not in (0, 1)
        or (version == 1 and length != 32)
        or fields >> 10
        or not 20 <= length <= size
        or size != len(raw)
    ):
        raise ValueError(
            "APR header framing: "
            + json.dumps(
                {
                    "bytes": len(raw),
                    "header_fields": hex(fields),
                    "declared_size": size,
                    "header_bytes": length,
                    "opcode": hex(opcode),
                },
                sort_keys=True,
            )
        )
    if src_domain > 7 or dst_domain > 7:
        raise ValueError("APR domain")
    return {
        "bytes": size,
        "header_bytes": length,
        "type": (fields >> 8) & 3,
        "source_service": source,
        "source_domain": src_domain,
        "destination_service": dest,
        "destination_domain": dst_domain,
        "opcode": hex(opcode),
    }


def announcement(kind, address):
    if kind not in (4, 5) or address[0] != 1 or not 16384 <= address[1] < pdr.CTRL:
        raise ValueError("Invalid announcement")
    return struct.pack("<IIIII", kind, SERVICE, VERSION, *address)


def receive(conn):
    # One extra byte detects oversized datagrams; never forward truncation.
    raw = ctypes.create_string_buffer(MAX_PACKET + 1)
    node, port = ctypes.c_uint32(), ctypes.c_uint32()
    size = conn.lib.qrtr_recvfrom(
        conn.fd, raw, len(raw), ctypes.byref(node), ctypes.byref(port)
    )
    if size < 0:
        raise OSError(ctypes.get_errno(), "QRTR receive")
    return (node.value, port.value), raw.raw[:size]


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--label", required=True)
    parser.add_argument("--qualification", type=Path)
    parser.add_argument(
        "--serve",
        action="store_true",
        help="Serve this qualified boot until stopped or invalidated",
    )
    parser.add_argument("--target", type=int, choices=(2, 3), default=2)
    args = parser.parse_args()
    assert re.fullmatch(r"[a-z0-9-]{1,32}", args.label)
    assert os.geteuid() == 0
    boot = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    assert boot == os.environ["ONEPLUS8_EXPECTED_BOOT"]
    if args.serve:
        lifetime.check_qualification(args.qualification, boot)
    else:
        proof = json.loads(
            Path("/run/oneplus8-qrtr-announce-wire-test.json").read_text()
        )
        assert proof["boot"] == boot and proof["passed"] and proof["sockets_closed"]
    servers = []
    for line in subprocess.check_output(
        ["qrtr-lookup"], text=True, timeout=5
    ).splitlines()[1:]:
        try:
            servers.append(tuple(map(int, line.split()[:5])))
        except ValueError:
            continue
    upstream_peer = select_upstream(servers)
    output = Path("/run/oneplus8-voice-apr-relay-" + args.label + ".json")
    ready = output.with_suffix(".ready")
    assert not output.exists() and not ready.exists()
    conn = pdr.probe.QRTR()
    libc = ctypes.CDLL(None, use_errno=True)
    if libc.bind(conn.fd, struct.pack("<H2xII", socket.AF_QIPCRTR, 1, 0), 12):
        conn.close()
        raise OSError(ctypes.get_errno(), "QRTR bind")
    os.set_blocking(conn.fd, False)
    address = pdr.local_address(conn)
    clients = {}
    stopping = False
    announced = False
    watch = None
    result = {
        "boot": boot,
        "started": time.time(),
        "local": address,
        "upstream": upstream_peer,
        "target": args.target,
        "scope": "Forward unchanged APR packets; retain headers only, never payloads or audio",
        "events": [],
    }

    writer = lifetime.StatusWriter(output, result, 0.25 if args.serve else 0)
    save = writer.changed

    def stop(signum, frame):
        nonlocal stopping
        stopping = True

    signal.signal(signal.SIGTERM, stop)
    signal.signal(signal.SIGINT, stop)
    try:
        if args.serve:
            lifetime.check_mailbox()
            watch = lifetime.EndpointWatch(pdr.probe.QRTR, pdr.send, receive)
            if watch.state.present[(SERVICE, VERSION)] != upstream_peer:
                raise RuntimeError("ADSP APR endpoint changed during discovery")
        pdr.send(conn, (args.target, pdr.CTRL), announcement(4, address))
        announced = True
        result["phase"] = "relaying"
        save()
        ready.write_text("Targeted APR service announcement sent\n")
        ready.chmod(0o600)
        deadline = time.monotonic() + 600
        while not stopping and (args.serve or time.monotonic() < deadline):
            writer.flush()
            if watch:
                watch.poll()
                lifetime.check_mailbox()
            upstream = {client.fd: (peer, client) for peer, client in clients.items()}
            for fd in select.select([conn.fd, *upstream], [], [], 0.25)[0]:
                if fd == conn.fd:
                    peer, raw = receive(conn)
                    if peer[0] not in (2, 3) or peer[1] == pdr.CTRL:
                        result["ignored_packets"] = result.get("ignored_packets", 0) + 1
                        save()
                        continue
                    fields = header(raw)
                    if peer not in clients:
                        if len(clients) >= 4:
                            raise ValueError("Client bound")
                        clients[peer] = pdr.probe.QRTR()
                        os.set_blocking(clients[peer].fd, False)
                    pdr.send(clients[peer], upstream_peer, raw)
                    direction = "modem to ADSP"
                else:
                    peer, client = upstream[fd]
                    source, raw = receive(client)
                    if source != upstream_peer:
                        continue
                    fields = header(raw)
                    pdr.send(conn, peer, raw)
                    direction = "ADSP to modem"
                lifetime.event(result, {"direction": direction, **fields}, 256)
                save()
        result["phase"] = "stopped"
    except (OSError, ValueError, RuntimeError) as error:
        result["phase"] = "stopped on error"
        result["error_type"] = type(error).__name__
        result["error"] = str(error)
    finally:
        ready.unlink(missing_ok=True)
        if announced:
            try:
                pdr.send(conn, (args.target, pdr.CTRL), announcement(5, address))
                result["withdrawal_sent"] = True
            except OSError:
                result["withdrawal_sent"] = False
        for client in clients.values():
            client.close()
        conn.close()
        result["sockets_closed"] = True
        if watch:
            watch.close()
        result["finished"] = time.time()
        save(force=True)
    return 1 if result["phase"] == "stopped on error" else 0


if __name__ == "__main__":
    raise SystemExit(main())

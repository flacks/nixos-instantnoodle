"""Private sequential transport for the supervised modem audio executor."""

import json
import socket
import struct
import subprocess
import time

from session import Session

DRAIN_TIMEOUT = 5


def report_drain(connection, serial):
    connection.send(json.dumps({"event": "drained", "serial": serial}).encode())
    connection.shutdown(socket.SHUT_WR)
    # A release may arrive while hardware cleanup runs. Closing a Linux
    # seqpacket socket with that request unread resets its peer and discards
    # the cleanup receipt. Half-close first, then consume late requests until
    # the controller closes. No hardware operation runs after cleanup.
    deadline = time.monotonic() + DRAIN_TIMEOUT
    while (remaining := deadline - time.monotonic()) > 0:
        connection.settimeout(min(0.5, remaining))
        try:
            data, _, _, _ = connection.recvmsg(2048)
        except TimeoutError:
            continue
        if not data:
            return


def serve_connection(connection, backend, uid):
    # The socket path's mode and peer credentials both restrict this API.
    _, peer_uid, _ = struct.unpack(
        "3i",
        connection.getsockopt(
            socket.SOL_SOCKET, socket.SO_PEERCRED, struct.calcsize("3i")
        ),
    )
    if peer_uid != uid:
        return
    connection.settimeout(0.5)
    session = Session(backend)
    deadline = time.monotonic() + 5
    try:
        while not session.closed:
            session.check()
            if session.phase == "unbound" and time.monotonic() > deadline:
                return
            try:
                data, _, flags, _ = connection.recvmsg(2048)
            except TimeoutError:
                continue
            if not data:
                return
            if flags & socket.MSG_TRUNC:
                raise RuntimeError("Oversized route request")
            try:
                request = json.loads(data)
            except (ValueError, UnicodeError):
                raise RuntimeError("Invalid route request") from None
            reply = session.request(request)
            connection.send(json.dumps(reply).encode())
    except (OSError, RuntimeError, ValueError, TypeError, subprocess.SubprocessError):
        # No private request fields or subprocess diagnostics reach the log.
        # Close/drain first. A lost reply is never mistaken for a new owner.
        pass
    finally:
        notify_drain = not session.closed and session.phase != "unbound"
        # This event is proof only after cleanup succeeded. A failed close
        # propagates to the supervisor and never produces a clean receipt.
        session.close()
        if notify_drain:
            try:
                report_drain(connection, session.serial)
            except OSError:
                pass  # A vanished controller cannot receive cleanup proof.

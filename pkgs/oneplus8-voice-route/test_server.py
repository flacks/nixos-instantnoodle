"""Real local sockets exercise controller loss and peer authorization."""

import json
import os
import socket
import threading
import time
import unittest
from unittest.mock import patch

from server import report_drain, serve_connection
from test_session import Backend


class ServerTests(unittest.TestCase):
    def test_actual_owner_socket_controls_and_drains_on_disconnect(self):
        backend = Backend()
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        errors = []

        def serve():
            try:
                with child:
                    serve_connection(child, backend, os.getuid())
            except Exception as error:  # noqa: BLE001 - propagate all worker test failures
                errors.append(error)

        worker = threading.Thread(target=serve)
        worker.start()
        with parent:
            parent.settimeout(2)
            for serial, fields in enumerate(
                (
                    {
                        "operation": "bind",
                        "call": "/org/freedesktop/ModemManager1/Call/1",
                    },
                    {"operation": "quiesce"},
                    {"operation": "prepare", "source": "11", "sink": "12"},
                    {"operation": "mute", "muted": False},
                ),
                1,
            ):
                parent.send(json.dumps({"serial": serial, **fields}).encode())
                self.assertEqual(json.loads(parent.recv(2048))["serial"], serial)
        worker.join(3)
        self.assertFalse(worker.is_alive())
        self.assertFalse(errors)
        self.assertEqual(backend.events[-1], ("cleanup",))

    def test_call_end_acknowledges_cleanup_before_disconnect(self):
        self.check_call_end(False)

    def test_failed_cleanup_never_acknowledges_drain(self):
        self.check_call_end(True)

    def test_late_release_during_cleanup_preserves_drain_receipt(self):
        backend = Backend()
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        ended = threading.Event()
        cleaning = threading.Event()
        finish_cleanup = threading.Event()
        errors = []
        cleanup = backend.cleanup

        def check():
            if ended.is_set():
                raise RuntimeError("Call ended")

        def paused_cleanup():
            cleaning.set()
            if not finish_cleanup.wait(2):
                raise RuntimeError("Test cleanup timed out")
            cleanup()

        backend.check = check
        backend.cleanup = paused_cleanup

        def serve():
            try:
                with child:
                    serve_connection(child, backend, os.getuid())
            except Exception as error:  # noqa: BLE001 - propagate all worker test failures
                errors.append(error)

        worker = threading.Thread(target=serve)
        worker.start()
        try:
            parent.settimeout(2)
            parent.send(
                b'{"serial":1,"operation":"bind","call":"/org/freedesktop/ModemManager1/Call/1"}'
            )
            self.assertEqual(json.loads(parent.recv(2048))["phase"], "phone")
            ended.set()
            self.assertTrue(cleaning.wait(2))
            parent.send(b'{"serial":2,"operation":"release"}')
            finish_cleanup.set()
            # The consumer can dispatch its socket after the executor has
            # finished cleanup. Closing with the unread release resets the
            # peer and discards this positive cleanup receipt on Linux.
            worker.join(0.1)
            self.assertEqual(
                json.loads(parent.recv(2048)), {"event": "drained", "serial": 1}
            )
            self.assertEqual(parent.recv(2048), b"")
        finally:
            finish_cleanup.set()
            parent.close()
            worker.join(3)
        self.assertFalse(worker.is_alive())
        self.assertFalse(errors)
        self.assertEqual(backend.events[-1], ("cleanup",))

    def check_call_end(self, fail_cleanup):
        backend = Backend()
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        errors = []
        ended = threading.Event()
        backend.fail_cleanup = fail_cleanup

        def check():
            if ended.is_set():
                raise RuntimeError("Call ended")

        backend.check = check

        def serve():
            try:
                with child:
                    serve_connection(child, backend, os.getuid())
            except Exception as error:  # noqa: BLE001 - propagate all worker test failures
                errors.append(error)

        worker = threading.Thread(target=serve)
        worker.start()
        with parent:
            parent.settimeout(2)
            parent.send(
                b'{"serial":1,"operation":"bind","call":"/org/freedesktop/ModemManager1/Call/1"}'
            )
            self.assertEqual(json.loads(parent.recv(2048))["phase"], "phone")
            ended.set()
            packet = parent.recv(2048)
            if fail_cleanup:
                self.assertEqual(packet, b"")
            else:
                self.assertTrue(packet, "Hangup lost the hardware cleanup result")
                self.assertEqual(json.loads(packet), {"event": "drained", "serial": 1})
                self.assertEqual(parent.recv(2048), b"")
            self.assertEqual(backend.events[-1], ("cleanup",))
        worker.join(3)
        self.assertFalse(worker.is_alive())
        self.assertEqual(len(errors), int(fail_cleanup))

    def test_other_uid_never_reaches_hardware(self):
        backend = Backend()
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, child:
            serve_connection(child, backend, os.getuid() + 1)
        self.assertFalse(backend.events)

    def test_drain_wait_is_bounded_without_controller_close(self):
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, child, patch("server.DRAIN_TIMEOUT", 0.05):
            started = time.monotonic()
            report_drain(child, 7)
            self.assertLess(time.monotonic() - started, 1)
            self.assertEqual(
                json.loads(parent.recv(2048)), {"event": "drained", "serial": 7}
            )
            self.assertEqual(parent.recv(2048), b"")

    def test_bad_packet_after_binding_still_drains(self):
        backend = Backend()
        parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        with parent, child:
            parent.send(
                b'{"serial":1,"operation":"bind","call":"/org/freedesktop/ModemManager1/Call/1"}'
            )
            parent.send(b"x" * 3000)
            parent.shutdown(socket.SHUT_WR)
            serve_connection(child, backend, os.getuid())
        self.assertEqual(backend.events[-1], ("cleanup",))


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Exercise reset detection and bounded histories without modem hardware."""

import struct
import json
import tempfile
import unittest
from unittest.mock import patch
from pathlib import Path

import lifetime


class LifetimeTests(unittest.TestCase):
    def test_apr_port_is_discovered_then_pinned_for_this_lifetime(self):
        for port in (9, 10):
            state = lifetime.EndpointState()
            packet = struct.pack("<IIIII", 4, 4101, 2, 5, port)
            state.receive((1, lifetime.CTRL), packet)
            state.receive((1, lifetime.CTRL), packet)
            self.assertEqual(state.present[(4101, 2)], (5, port))
            with self.assertRaisesRegex(RuntimeError, "replaced"):
                state.receive(
                    (1, lifetime.CTRL),
                    struct.pack("<IIIII", 4, 4101, 2, 5, port + 1),
                )
            with self.assertRaisesRegex(RuntimeError, "withdrawn"):
                state.receive(
                    (1, lifetime.CTRL),
                    struct.pack("<IIIII", 5, 4101, 2, 5, port),
                )

    def test_apr_discovery_rejects_foreign_nodes_and_invalid_ports(self):
        for node, port in ((3, 10), (5, 0), (5, lifetime.CTRL), (5, 0xFFFFFFFF)):
            with self.assertRaises(RuntimeError):
                lifetime.EndpointState().receive(
                    (1, lifetime.CTRL),
                    struct.pack("<IIIII", 4, 4101, 2, node, port),
                )

    def test_throttled_handshake_is_published_without_another_packet(self):
        with (
            tempfile.TemporaryDirectory() as directory,
            patch.object(lifetime.time, "monotonic") as now,
        ):
            path = Path(directory) / "state.json"
            state = {"events": []}
            writer = lifetime.StatusWriter(path, state, 0.25)
            now.return_value = 0
            writer.changed()
            now.return_value = 0.01
            state["events"].append({"kind": "transport handshake"})
            writer.changed()
            self.assertEqual(json.loads(path.read_text())["events"], [])
            now.return_value = 0.3
            writer.flush()
            self.assertEqual(json.loads(path.read_text()), state)
            self.assertFalse(writer.dirty)
            self.assertEqual(path.stat().st_mode & 0o777, 0o600)

    def state(self):
        state = lifetime.EndpointState()
        for (service, instance), (node, port) in lifetime.SERVICES.items():
            state.receive(
                (1, lifetime.CTRL),
                struct.pack("<IIIII", 4, service, instance, node, port or 55),
            )
        self.assertTrue(state.ready)
        return state

    def test_withdrawal_requires_recovery_even_at_same_address(self):
        for (service, instance), (node, port) in lifetime.SERVICES.items():
            state = self.state()
            with self.assertRaisesRegex(RuntimeError, "withdrawn"):
                state.receive(
                    (1, lifetime.CTRL),
                    struct.pack("<IIIII", 5, service, instance, node, port or 55),
                )

    def test_moved_or_duplicate_upstream_is_rejected(self):
        for address in ((3, 56), (4, 55)):
            state = self.state()
            with self.assertRaises(RuntimeError):
                state.receive(
                    (1, lifetime.CTRL), struct.pack("<IIIII", 4, 9, 2, *address)
                )

    def test_only_local_name_server_updates_discovery(self):
        state = self.state()
        state.receive((2, lifetime.CTRL), struct.pack("<IIIII", 5, 9, 2, 3, 55))
        state.receive((1, lifetime.CTRL), struct.pack("<IIIII", 4, 9, 2, 3, 55))
        self.assertTrue(state.ready)

    def test_history_does_not_stop_transport_or_grow_without_bound(self):
        result = {"events": []}
        for index in range(10000):
            lifetime.event(result, {"index": index}, 128)
        self.assertEqual(result["event_count"], 10000)
        self.assertEqual(len(result["events"]), 128)
        self.assertEqual(result["events"][-1]["index"], 9999)

    def test_pending_transactions_have_a_deadline(self):
        self.assertFalse(lifetime.pending_expired({}, 100))
        self.assertFalse(lifetime.pending_expired({7: 95.01}, 100))
        self.assertTrue(lifetime.pending_expired({7: 95, 8: 99}, 100))

    def test_mailbox_and_calibration_invalidation(self):
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            mailbox = root / "oneplus8_voice_mailbox/parameters"
            mailbox.mkdir(parents=True)
            (mailbox / "result").write_text("0\n")
            (mailbox / "invalidated").write_text("N\n")
            lifetime.check_mailbox(root)
            (mailbox / "invalidated").write_text("Y\n")
            with self.assertRaises(RuntimeError):
                lifetime.check_mailbox(root)
            (mailbox / "invalidated").write_text("N\n")
            calibration = root / "oneplus8_voice_calibration/parameters"
            calibration.mkdir(parents=True)
            (calibration / "invalidated").write_text("Y\n")
            with self.assertRaises(RuntimeError):
                lifetime.check_mailbox(root)


unittest.main()

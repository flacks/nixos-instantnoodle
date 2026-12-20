"""Exercise relay cold startup without diagnostic receipts or QRTR hardware."""

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import stat
import subprocess
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import MagicMock, patch

import lifetime


class QualificationTests(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory()
        self.addCleanup(self.directory.cleanup)
        self.root = Path(self.directory.name)
        for path, value in {
            "proc/sys/kernel/random/boot_id": "current-boot\n",
            "sys/module/qrtr/notes/.note.gnu.build-id": "qualified module",
            "sys/module/oneplus8_voice_mailbox/parameters/result": "0\n",
            "sys/module/oneplus8_voice_mailbox/parameters/invalidated": "N\n",
        }.items():
            dest = self.root / path
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_text(value)
        self.path = self.root / "qualification.json"
        self.config = {
            "boot": "current-boot",
            "kernel": str(self.root / "run/booted-system"),
            "modules": {"qrtr": hashlib.sha256(b"qualified module").hexdigest()},
            "audio_pd": {"pid": "42", "invocation": "a" * 32},
        }
        self.path.write_text(json.dumps(self.config))
        self.path.chmod(0o600)
        self.owner = self.enterContext(patch.object(lifetime.os, "fstat"))
        self.owner.return_value = SimpleNamespace(
            st_uid=0, st_mode=stat.S_IFREG | 0o600
        )
        self.process = self.enterContext(
            patch.object(lifetime.subprocess, "check_output")
        )
        self.process.return_value = "MainPID=42\nInvocationID=" + "a" * 32 + "\n"

    def check(self):
        lifetime.check_qualification(self.path, "current-boot", self.root)

    def test_current_qualified_boot_needs_no_manual_receipts(self):
        self.check()

    def test_relay_rechecks_owner_once_after_timeout(self):
        timeout = subprocess.TimeoutExpired("systemctl", 5)
        same = self.process.return_value
        for reply, error in ((same, None), (same.replace("a" * 32, "b" * 32), RuntimeError),
                             (timeout, subprocess.TimeoutExpired)):
            with self.subTest(reply=reply):
                self.process.reset_mock()
                self.process.side_effect = [timeout, reply]
                if error:
                    with self.assertRaises(error):
                        self.check()
                else:
                    self.check()
                self.assertEqual(self.process.call_count, 2)
                first, second = self.process.call_args_list
                self.assertEqual(first.args[0][:3], ["systemctl", "show", "oneplus8-audio-pd.service"])
                self.assertEqual(first.args, second.args)
                self.assertEqual([first.kwargs["timeout"], second.kwargs["timeout"]], [5, 2])

    def test_missing_or_unsafe_qualification_is_rejected(self):
        with self.assertRaises(RuntimeError):
            lifetime.check_qualification(None, "current-boot", self.root)
        for uid, mode in ((1000, stat.S_IFREG | 0o600), (0, stat.S_IFREG | 0o666)):
            self.owner.return_value = SimpleNamespace(st_uid=uid, st_mode=mode)
            with self.assertRaises(RuntimeError):
                self.check()

    def test_previous_boot_or_kernel_cannot_qualify(self):
        for key in ("boot", "kernel"):
            self.path.write_text(json.dumps({**self.config, key: "old"}))
            with self.assertRaises(RuntimeError):
                self.check()

    def test_different_qrtr_or_invalidated_mailbox_is_rejected(self):
        note = self.root / "sys/module/qrtr/notes/.note.gnu.build-id"
        note.write_text("different implementation")
        with self.assertRaises(RuntimeError):
            self.check()
        note.write_text("qualified module")
        (
            self.root / "sys/module/oneplus8_voice_mailbox/parameters/invalidated"
        ).write_text("Y")
        with self.assertRaises(RuntimeError):
            self.check()

    def test_reused_pid_with_new_invocation_is_rejected(self):
        self.process.return_value = "MainPID=42\nInvocationID=" + "b" * 32 + "\n"
        with self.assertRaisesRegex(RuntimeError, "owner changed"):
            self.check()


class RelayStartupTests(unittest.TestCase):
    def test_snapshot_watch_mismatch_does_not_advertise_or_publish_ready(self):
        spec = importlib.util.spec_from_file_location(
            "apr_relay", Path(__file__).with_name("oneplus8-voice-apr-relay.py")
        )
        relay = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(relay)
        for snapshot, watched in ((9, 10), (10, 9)):
            conn = MagicMock(fd=123)
            watch = MagicMock()
            watch.state.present = {(4101, 2): (5, watched)}
            with (
                self.subTest(snapshot=snapshot, watched=watched),
                patch(
                    "sys.argv",
                    [
                        "apr_relay",
                        "--serve",
                        "--label",
                        "race",
                        "--qualification",
                        "/run/qualification.json",
                    ],
                ),
                patch.object(os, "geteuid", return_value=0),
                patch.dict(os.environ, {"ONEPLUS8_EXPECTED_BOOT": "current-boot"}),
                patch.object(Path, "read_text", return_value="current-boot"),
                patch.object(Path, "exists", return_value=False),
                patch.object(Path, "unlink"),
                patch.object(Path, "write_text") as publish,
                patch.object(
                    relay.subprocess,
                    "check_output",
                    return_value=f"Service Version Instance Node Port\n4101 2 0 5 {snapshot}\n",
                ),
                patch.object(lifetime, "check_qualification"),
                patch.object(lifetime, "check_mailbox"),
                patch.object(lifetime, "EndpointWatch", return_value=watch),
                patch.object(lifetime, "StatusWriter"),
                patch.object(relay.pdr.probe, "QRTR", return_value=conn),
                patch.object(relay.pdr, "local_address", return_value=(1, 16430)),
                patch.object(relay.pdr, "send") as send,
                patch.object(
                    relay.ctypes,
                    "CDLL",
                    return_value=SimpleNamespace(bind=lambda *_args: 0),
                ),
                patch.object(os, "set_blocking"),
                patch.object(relay.signal, "signal"),
            ):
                self.assertEqual(relay.main(), 1)
                send.assert_not_called()
                publish.assert_not_called()
                conn.close.assert_called_once()
                watch.close.assert_called_once()

    def test_both_entrypoints_use_qualification_before_opening_sockets(self):
        class QualifiedBoundary(Exception):
            pass

        for name in ("oneplus8-voice-apr-relay", "oneplus8-voice-pdr-direct-relay"):
            spec = importlib.util.spec_from_file_location(
                name, Path(__file__).with_name(name + ".py")
            )
            relay = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(relay)
            with (
                self.subTest(relay=name),
                patch(
                    "sys.argv",
                    [
                        name,
                        "--serve",
                        "--label",
                        "cold-test",
                        "--qualification",
                        "/run/qualification.json",
                    ],
                ),
                patch.object(os, "geteuid", return_value=0),
                patch.dict(os.environ, {"ONEPLUS8_EXPECTED_BOOT": "current-boot"}),
                patch.object(Path, "exists", return_value=False),
                patch.object(
                    Path, "read_text", side_effect=lambda p=None: "current-boot"
                ),
                patch.object(
                    lifetime, "check_qualification", side_effect=QualifiedBoundary
                ) as check,
            ):
                with self.assertRaises(QualifiedBoundary):
                    relay.main()
                check.assert_called_once_with(
                    Path("/run/qualification.json"), "current-boot"
                )


unittest.main()

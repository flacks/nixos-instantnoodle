"""Exercise relay cold startup without diagnostic receipts or QRTR hardware."""

import hashlib
import importlib.util
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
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
            "audio_pd": {"pid": str(os.getpid()), "invocation": "a" * 32},
        }
        self.path.write_text(json.dumps(self.config))
        self.path.chmod(0o600)
        self.owner = self.enterContext(patch.object(lifetime.os, "fstat"))
        self.owner.return_value = SimpleNamespace(
            st_uid=0, st_mode=stat.S_IFREG | 0o600
        )
        group = self.root / "sys/fs/cgroup/system.slice/oneplus8-audio-pd.service"
        group.mkdir(parents=True)
        self.members = group / "cgroup.procs"
        self.members.write_text(f"{os.getpid()}\n")
        self.invocation = self.enterContext(patch.object(os, "getxattr"))
        self.invocation.return_value = b"a" * 32

    def test_qualification_survives_repeated_manager_timeouts(self):
        with patch("subprocess.Popen", side_effect=subprocess.TimeoutExpired("systemctl", 5)) as spawn:
            for _ in range(50):
                self.check()
            spawn.assert_not_called()
        self.invocation.assert_called_with(self.members.parent, "trusted.invocation_id")

    def test_missing_replaced_or_ambiguous_member_is_rejected(self):
        for members in ("", "42\n", f"{os.getpid()}\n99\n"):
            self.members.write_text(members)
            with self.assertRaises(RuntimeError):
                self.check()

    def test_owner_change_during_read_is_rejected(self):
        self.invocation.side_effect = [b"a" * 32, b"b" * 32]
        with self.assertRaises(RuntimeError):
            self.check()

    def test_observation_failure_is_not_cached(self):
        self.check()
        self.invocation.side_effect = PermissionError
        with self.assertRaises(PermissionError):
            self.check()

    def test_dead_member_fails_even_with_matching_group_snapshot(self):
        with subprocess.Popen([sys.executable, "-c", "pass"]) as child:
            os.waitid(os.P_PID, child.pid, os.WEXITED | os.WNOWAIT)
            self.members.write_text(f"{child.pid}\n")
            self.config["audio_pd"]["pid"] = str(child.pid)
            self.path.write_text(json.dumps(self.config))
            with self.assertRaisesRegex(RuntimeError, "owner changed"):
                self.check()

    def test_invalid_owner_is_rejected_before_opening_pid(self):
        for pid, token in (("0", "a" * 32), (True, "a" * 32), ("1", "0" * 32), ("1", "")):
            self.config["audio_pd"] = dict(pid=pid, invocation=token)
            self.path.write_text(json.dumps(self.config))
            with patch.object(os, "pidfd_open", side_effect=AssertionError):
                with self.assertRaises(RuntimeError):
                    self.check()

    def check(self):
        lifetime.check_qualification(self.path, "current-boot", self.root)

    def test_current_qualified_boot_needs_no_manual_receipts(self):
        self.check()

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
        self.invocation.return_value = b"b" * 32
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

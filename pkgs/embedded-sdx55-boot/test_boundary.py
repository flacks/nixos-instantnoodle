"""Exercise live policy parsing, topology validation and subprocess boundaries."""

import errno
import fcntl
import io
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

import boot


class PolicyTests(unittest.TestCase):
    def policy(self, durable="true", live="enabled", networking="true"):
        text = f"[main]\nWWANEnabled={durable}\nNetworkingEnabled={networking}\n"
        with (
            patch.object(Path, "read_text", return_value=text),
            patch.object(boot, "read_command", return_value=live),
        ):
            return boot.desired_enabled()

    def test_enabled_requires_live_and_persistent_policy(self):
        self.assertTrue(self.policy())
        self.assertFalse(self.policy(durable="false"))
        self.assertFalse(self.policy(live="disabled"))
        self.assertFalse(self.policy(networking="false"))

    def test_uncertain_policy_is_not_enablement(self):
        with self.assertRaises(ValueError):
            self.policy(durable="maybe")
        with self.assertRaises(boot.BootFailure):
            self.policy(live="unavailable")
        with (
            patch.object(Path, "read_text", side_effect=PermissionError),
            self.assertRaises(PermissionError),
        ):
            boot.desired_enabled()

    def test_owner_queries_reject_transitional_and_unknown_states(self):
        for state, pid, ok in [
            ("inactive", 0, True),
            ("failed", 0, True),
            ("active", 1, False),
            ("activating", 0, False),
            ("inactive", 1, False),
            ("unknown", 0, False),
        ]:
            with (
                self.subTest(state=state, pid=pid),
                patch.object(
                    boot,
                    "read_command",
                    return_value=f"ActiveState={state}\nMainPID={pid}\nControlPID=0",
                ),
            ):
                if ok:
                    boot.owners_idle()
                else:
                    with self.assertRaises(boot.BootFailure):
                        boot.owners_idle()

    def test_control_process_also_blocks_reset(self):
        with (
            patch.object(
                boot,
                "read_command",
                return_value="ActiveState=inactive\nMainPID=0\nControlPID=123",
            ),
            self.assertRaises(boot.BootFailure),
        ):
            boot.owners_idle()


class TopologyTests(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.TemporaryDirectory(
            dir=os.environ.get("TMPDIR", "/dev/shm")
        )
        self.addCleanup(self.work.cleanup)
        self.bus = Path(self.work.name)
        self.device = self.bus / "0002:01:00.0"
        self.device.mkdir()
        for name, value in [
            ("vendor", "0x17cb"),
            ("device", "0x0306"),
            ("subsystem_vendor", "0x17cb"),
            ("subsystem_device", "0x010c"),
            ("reset_method", "bus"),
        ]:
            (self.device / name).write_text(value)
        (self.device / "driver").symlink_to(self.bus / "mhi-pci-generic")
        self.mhi = self.device / "mhi1"
        self.mhi.mkdir()
        for name in ("PCI", "TOPOLOGY"):
            p = patch.object(boot, name, self.device)
            p.start()
            self.addCleanup(p.stop)

    def test_exclusive_expected_modem(self):
        self.assertEqual(boot.validate_device(), self.mhi)

    def test_shared_bus_rejected(self):
        (self.bus / "0002:01:00.1").mkdir()
        with self.assertRaisesRegex(boot.BootFailure, "Shared reset bus"):
            boot.validate_device()

    def test_other_modem_and_reset_method_rejected(self):
        for name, replacement in [("device", "0x0304"), ("reset_method", "flr bus")]:
            old = (self.device / name).read_text()
            (self.device / name).write_text(replacement)
            with self.assertRaises(boot.BootFailure):
                boot.validate_device()
            (self.device / name).write_text(old)

    def test_ambiguous_controller_rejected(self):
        (self.device / "mhi2").mkdir()
        with self.assertRaisesRegex(boot.BootFailure, "Ambiguous"):
            boot.validate_device()

    def test_admission_is_exclusive_and_survives_another_instance(self):
        with (
            patch.object(boot, "STATE", self.bus),
            patch.object(boot, "transport", return_value=(self.mhi, 100)),
        ):
            one = boot.Device()
            two = boot.Device()
            try:
                one.admit_reset()
                with self.assertRaises(FileExistsError):
                    two.admit_reset()
            finally:
                for instance in (one, two):
                    if getattr(instance, "transport_fd", None) is not None:
                        os.close(instance.transport_fd)
            self.assertTrue((self.bus / "reset-attempt.json").is_file())

    def test_loader_inherits_lifetime_lock(self):
        with (self.bus / "lock").open("a") as owner:
            device = boot.Device(owner.fileno())
            with (
                patch.object(boot, "transport"),
                patch.object(boot, "command", return_value=(75, None)) as run,
            ):
                self.assertEqual(device.transfer(), 75)
            self.assertEqual(run.call_args.kwargs["pass_fds"], (owner.fileno(),))

    def test_success_requires_both_runtime_channels(self):
        device = boot.Device()

        def immediate(probe, seconds, description):
            boot.require(probe(), description)

        with patch.object(boot, "bounded_wait", side_effect=immediate):
            with self.assertRaises(boot.BootFailure):
                device.verify_mission()
            (self.mhi / "mhi1_IP_HW0").mkdir()
            with self.assertRaises(boot.BootFailure):
                device.verify_mission()
            (self.mhi / "mhi1_EFS").mkdir()
            device.verify_mission()


class ResetRegisterTests(unittest.TestCase):
    def test_failed_reset_is_never_flushed_again_during_close(self):
        class FailingRegister(io.RawIOBase):
            attempts = 0

            def writable(self):
                return True

            def write(self, data):
                self.attempts += 1
                raise OSError(errno.ENOTTY, "reset failed")

        register = FailingRegister()
        # Model both buffered Path.open and unbuffered os.write over the same
        # failing device. Buffered close used to submit the reset twice.
        stream = io.TextIOWrapper(io.BufferedWriter(register))
        with (
            patch.object(Path, "open", return_value=stream),
            patch.object(boot.os, "open", return_value=99),
            patch.object(
                boot.os, "write", side_effect=lambda fd, data: register.write(data)
            ),
            patch.object(boot.os, "close", side_effect=lambda fd: register.close()),
        ):
            with self.assertRaises(OSError) as error:
                boot.reset_register(Path("/reset"))
            self.assertEqual(error.exception.errno, errno.ENOTTY)
            self.assertEqual(register.attempts, 1)

    def test_short_reset_write_is_not_completed_or_retried(self):
        with (
            patch.object(boot.os, "open", return_value=99),
            patch.object(boot.os, "write", return_value=1) as write,
            patch.object(boot.os, "close") as close,
            self.assertRaises(boot.BootFailure),
        ):
            boot.reset_register(Path("/reset"))
        write.assert_called_once_with(99, b"1\n")
        close.assert_called_once_with(99)


class ChildTests(unittest.TestCase):
    def test_child_status_is_preserved(self):
        result, output = boot.command([sys.executable, "-c", "raise SystemExit(75)"], 5)
        self.assertEqual(result, 75)
        self.assertIsNone(output)

    def test_reset_child_inherits_exclusive_lock(self):
        with tempfile.TemporaryDirectory(
            dir=os.environ.get("TMPDIR", "/dev/shm")
        ) as root:
            path = Path(root) / "owner.lock"
            with path.open("a") as owner:
                fcntl.flock(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
                code = """
import fcntl, os, sys
fd = int(sys.argv[1])
assert os.fstat(fd).st_ino == os.stat(sys.argv[2]).st_ino
fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
with open(sys.argv[2]) as separate:
    try:
        fcntl.flock(separate, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except BlockingIOError:
        pass
    else:
        raise AssertionError('competing owner admitted')
"""
                status, _ = boot.command(
                    [sys.executable, "-c", code, str(owner.fileno()), str(path)],
                    5,
                    pass_fds=(owner.fileno(),),
                )
                self.assertEqual(status, 0)

    def test_unjoined_child_is_a_distinct_terminal_failure(self):
        child = Mock(pid=12345)
        child.communicate.side_effect = [
            subprocess.TimeoutExpired("fixture", 1),
            subprocess.TimeoutExpired("fixture", 2),
        ]
        with (
            patch.object(boot.subprocess, "Popen", return_value=child),
            patch.object(boot.os, "killpg"),
            self.assertRaises(boot.UnjoinedChildError),
        ):
            boot.command(["fixture"], 1)

    def test_timeout_terminates_and_joins_child(self):
        with tempfile.TemporaryDirectory(
            dir=os.environ.get("TMPDIR", "/dev/shm")
        ) as root:
            pid_file = Path(root) / "pid"
            code = 'import os,sys,time;open(sys.argv[1],"w").write(str(os.getpid()));time.sleep(30)'
            with self.assertRaises(subprocess.TimeoutExpired):
                boot.command([sys.executable, "-c", code, str(pid_file)], 1)
            self.assertFalse(Path("/proc", pid_file.read_text()).exists())


if __name__ == "__main__":
    unittest.main()

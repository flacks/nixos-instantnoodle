"""Real fd/topology fixture and bounded ordinary loader/Mission boundaries."""

import fcntl
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest.mock import patch

import boot
import firmware
from test_kernel_control import SAMPLES, raw


class ExecObserved(BaseException):
    pass


class FirmwareTests(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.addCleanup(self.work.cleanup)
        self.root = Path(self.work.name)
        self.pci = self.root / "pci/0002:00:00.0/0002:01:00.0"
        self.controller = self.pci / "mhi0"
        self.port = self.controller / "mhi0_FIREHOSE/wwan/null"
        self.port.mkdir(parents=True)
        (self.port / "dev").write_text("1:3\n")
        for name, value in (("vendor", "0x17cb"), ("device", "0x0306"),
                            ("subsystem_vendor", "0x17cb"), ("subsystem_device", "0x010c")):
            (self.pci / name).write_text(value)
        (self.pci / "driver").symlink_to(self.root / "mhi-pci-generic")
        # No reset_method exists: this adapter has no legacy reset authority.
        self.wwan = self.root / "class/wwan"
        self.wwan.mkdir(parents=True)
        (self.wwan / "null").symlink_to(self.port)
        self.channel = self.root / "channel"
        self.channel.symlink_to("/dev/null")
        self.board = self.root / "compatible"
        self.board.write_bytes(b"oneplus,instantnoodle\0qcom,sm8250\0")
        self.kernel = self.root / "kernel"
        self.kernel.mkdir()
        (self.kernel / "zImage").touch()
        self.booted = self.root / "booted-kernel"
        self.booted.symlink_to(self.kernel / "zImage")
        self.state = self.root / "state"
        self.state.mkdir()
        self.lock = (self.state / "owner.lock").open("a+")
        self.addCleanup(self.lock.close)
        fcntl.flock(self.lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        self.status_path = self.pci / "operational_recovery_status"
        self.loading = dict(SAMPLES["booting"], start_generation=1,
            start_attempted=True, power_up_generation=1, irqs_enabled=True)
        self.ready = dict(self.loading, phase="transport-ready", transport_ready=True)
        self.status_path.write_bytes(raw(self.loading))
        for module, name, value in (
            (boot, "PCI", self.pci), (boot, "TOPOLOGY", self.pci),
            (boot, "SAHARA", self.channel), (boot, "WWAN", self.wwan),
            (boot, "STATE", self.state), (boot, "KERNEL", str(self.kernel)),
            (firmware, "BOARD", self.board), (firmware, "BOOTED_KERNEL", self.booted),
        ):
            stub = patch.object(module, name, value)
            stub.start()
            self.addCleanup(stub.stop)

    def immediate(self, probe, seconds, description):
        boot.require(probe(), description)

    def mission_children(self):
        for suffix in ("_EFS", "_IP_HW0"):
            (self.controller / (self.controller.name + suffix)).mkdir(exist_ok=True)

    def test_exec_uses_exact_open_fd_and_preserves_lifetime_lock(self):
        captured = {}

        def execv(path, argv):
            self.assertEqual(path, boot.LOADER)
            self.assertEqual(argv[:2], [boot.LOADER, "--transport-fd"])
            self.assertEqual(argv[3:], ["/etc/embedded-sdx55/firmware", "/etc/embedded-sdx55/image-manifest"])
            captured["fd"] = int(argv[2])
            self.assertEqual(os.fstat(captured["fd"]).st_rdev, os.stat("/dev/null").st_rdev)
            self.assertTrue(os.get_inheritable(captured["fd"]))
            self.assertTrue(os.get_inheritable(self.lock.fileno()))
            # Replacing the name does not change the passed capability.
            self.channel.unlink()
            self.channel.symlink_to("/dev/zero")
            self.assertNotEqual(os.fstat(captured["fd"]).st_rdev, self.channel.stat().st_rdev)
            raise ExecObserved

        with patch.object(firmware.os, "execv", side_effect=execv):
            with self.assertRaises(ExecObserved):
                firmware.exec_transfer(self.lock.fileno(), 1)
        with self.assertRaises(OSError):
            os.fstat(captured["fd"])
        self.assertGreaterEqual(fcntl.fcntl(self.lock.fileno(), fcntl.F_GETFD), 0)

    def test_stale_blocked_or_unconsumed_generation_never_opens_channel(self):
        changes = ({"generation": 2}, {"context_generation": 2},
                   {"blocked": True}, {"requested": True}, {"detached": True},
                   {"initializing": True}, {"power_up_generation": 0},
                   {"start_attempted": False}, {"start_generation": 0},
                   {"start_result": -5}, {"irqs_enabled": False})
        for change in changes:
            self.status_path.write_bytes(raw(dict(self.loading, **change)))
            with self.subTest(change=change), patch.object(firmware.os, "open", wraps=os.open) as opened:
                with self.assertRaises(boot.BootFailure):
                    firmware.exec_transfer(self.lock.fileno(), 1)
                self.assertFalse(any(call.args[0] == self.channel for call in opened.call_args_list))

    def test_wrong_board_kernel_device_and_lock_refuse(self):
        for file, data in ((self.board, b"other,board\0"),
                           (self.pci / "device", b"0x0304")):
            previous = file.read_bytes()
            file.write_bytes(data)
            with self.assertRaises(boot.BootFailure):
                firmware.exec_transfer(self.lock.fileno(), 1)
            file.write_bytes(previous)
        with patch.object(boot, "KERNEL", "/wrong-kernel"), self.assertRaises(boot.BootFailure):
            firmware.exec_transfer(self.lock.fileno(), 1)
        with tempfile.TemporaryFile() as other, self.assertRaises(boot.BootFailure):
            firmware.exec_transfer(other.fileno(), 1)

    def test_wrong_device_number_closes_all_temporary_fds(self):
        (self.port / "dev").write_text("1:5\n")
        before = len(list(Path("/proc/self/fd").iterdir()))
        with patch.object(firmware.os, "execv") as execute:
            with self.assertRaisesRegex(boot.BootFailure, "does not match its pinned port"):
                firmware.exec_transfer(self.lock.fileno(), 1)
            execute.assert_not_called()
        self.assertEqual(len(list(Path("/proc/self/fd").iterdir())), before)

    def test_wrong_mhi_child_is_not_a_sahara_transport(self):
        wrong = self.controller / "mhi0_DIAG/wwan/null"
        wrong.mkdir(parents=True)
        (wrong / "dev").write_text("1:3\n")
        (self.wwan / "null").unlink()
        (self.wwan / "null").symlink_to(wrong)
        with self.assertRaises(boot.BootFailure):
            firmware.exec_transfer(self.lock.fileno(), 1)

    def test_generation_change_after_open_cannot_exec(self):
        real_open = os.open

        def opened(path, flags, *args, **kwargs):
            descriptor = real_open(path, flags, *args, **kwargs)
            if path == self.channel:
                self.status_path.write_bytes(raw(dict(self.loading, generation=2,
                    context_generation=2, start_generation=2, power_up_generation=2)))
            return descriptor

        with patch.object(firmware.os, "open", side_effect=opened), patch.object(firmware.os, "execv") as execv:
            with self.assertRaises(boot.BootFailure):
                firmware.exec_transfer(self.lock.fileno(), 1)
            execv.assert_not_called()

    def test_sysfs_port_replacement_after_open_cannot_exec(self):
        real_open = os.open

        def opened(path, flags, *args, **kwargs):
            descriptor = real_open(path, flags, *args, **kwargs)
            if path == self.channel:
                self.port.rename(self.port.parent / "retired")
                self.port.mkdir()
                (self.port / "dev").write_text("1:3\n")
            return descriptor

        with patch.object(firmware.os, "open", side_effect=opened), patch.object(firmware.os, "execv") as execv:
            with self.assertRaises(boot.BootFailure):
                firmware.exec_transfer(self.lock.fileno(), 1)
            execv.assert_not_called()

    def test_parent_bounds_one_worker_and_checks_actual_mission(self):
        self.mission_children()

        def command(argv, timeout, **kwargs):
            self.assertEqual(argv[1:3], ["-I", "-B"])
            self.assertEqual(argv[-3:], ["--operational-transfer-child", str(self.lock.fileno()), "1"])
            self.assertEqual(kwargs["pass_fds"], (self.lock.fileno(),))
            self.assertEqual(timeout, 90)
            self.status_path.write_bytes(raw(self.ready))
            return 0, None

        with patch.object(boot, "command", side_effect=command) as cmd, patch.object(boot, "bounded_wait", side_effect=self.immediate):
            receipt = firmware.transfer(self.lock.fileno(), 1)
            cmd.assert_called_once()
        self.assertIsInstance(receipt, firmware.MissionReceipt)
        self.assertEqual(receipt.generation, 1)
        self.assertEqual(receipt.controller, self.controller)

    def test_existing_mission_skips_duplicate_transfer(self):
        self.mission_children()
        self.status_path.write_bytes(raw(self.ready))
        with patch.object(boot, "command") as command, patch.object(boot, "bounded_wait", side_effect=self.immediate):
            receipt = firmware.transfer(self.lock.fileno(), 1)
            self.assertEqual(receipt.generation, 1)
            command.assert_not_called()

    def test_replacement_generation_uses_its_current_startup(self):
        self.mission_children()
        next_loading = dict(self.loading, generation=2, context_generation=2,
            source_generation=1, start_generation=2, power_up_generation=2,
            handoff_generation=2, retired_generation=1, joined_generation=1,
            phase="starting", effect_consumed=True, dma_fenced=True,
            old_retired=True, retirement_verified=True)
        self.status_path.write_bytes(raw(next_loading))

        def command(argv, timeout, **kwargs):
            self.assertEqual(argv[-1], "2")
            self.status_path.write_bytes(raw(dict(next_loading,
                phase="transport-ready", transport_ready=True)))
            return 0, None

        with patch.object(boot, "command", side_effect=command) as cmd, patch.object(boot, "bounded_wait", side_effect=self.immediate):
            receipt = firmware.transfer(self.lock.fileno(), 2)
            self.assertEqual(receipt.generation, 2)
            cmd.assert_called_once()

    def test_loader_errors_and_timeout_never_reset_or_retry(self):
        for result in (75, 1, -9):
            with self.subTest(result=result), patch.object(boot, "command", return_value=(result, None)) as command:
                failed = firmware.transfer(self.lock.fileno(), 1)
                self.assertEqual(failed, firmware.TransferFailure(1, result))
                command.assert_called_once()
        for error in (subprocess.TimeoutExpired("loader", 90), boot.UnjoinedChildError("still alive")):
            with self.subTest(error=type(error)), patch.object(boot, "command", side_effect=error) as command:
                with self.assertRaises(type(error)):
                    firmware.transfer(self.lock.fileno(), 1)
                command.assert_called_once()

    def test_success_without_current_mission_or_children_is_not_ready(self):
        for ready in (False, True):
            self.status_path.write_bytes(raw(self.ready if ready else self.loading))
            with self.subTest(ready=ready), patch.object(boot, "command", return_value=(0, None)), patch.object(boot, "bounded_wait", side_effect=self.immediate):
                with self.assertRaises(boot.BootFailure):
                    firmware.transfer(self.lock.fileno(), 1)

    def test_worker_arguments_reject_before_accessing_device(self):
        for lock, generation in (("03", "1"), ("-1", "1"), ("0", "01"),
                                 ("0", "0"), ("0", str(1 << 64))):
            with self.subTest(lock=lock, generation=generation), patch.object(firmware, "exec_transfer") as execute:
                with self.assertRaises(boot.BootFailure):
                    firmware.child(lock, generation)
                execute.assert_not_called()

    def test_isolated_internal_entry_imports_only_packaged_code(self):
        run = subprocess.run([sys.executable, "-I", "-B", str(Path(boot.__file__).resolve()),
            "--operational-transfer-child", "0", "01"], capture_output=True, text=True, timeout=5)
        self.assertEqual(run.returncode, 1)
        self.assertIn("Invalid transfer child arguments", run.stderr)
        self.assertNotIn("ModuleNotFoundError", run.stderr)
        self.assertNotIn("Traceback", run.stderr)


if __name__ == "__main__":
    unittest.main()

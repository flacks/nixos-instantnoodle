"""Guard the separate held-startup helper and its real admission contract."""

import json
import os
import struct
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock, call, patch

import boot
import qualification


class HelloTests(unittest.TestCase):
    def observe(
        self,
        fields=None,
        packet=None,
        ready=True,
        request_debug=False,
        written=12,
        command_packet=None,
        hello_written=48,
    ):
        if command_packet is None:
            command_packet = struct.pack("<2I", 11, 8)
        if packet is None:
            fields = fields or [1, 48, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0]
            packet = struct.pack("<12I", *fields)
        with (
            patch.object(boot, "transport") as transport,
            patch.object(Path, "resolve", return_value=Path("/fixture")),
            patch.object(qualification.os, "open", return_value=42),
            patch.object(qualification.os, "close") as close,
            patch.object(
                qualification.os, "read", side_effect=[packet, command_packet]
            ),
            patch.object(
                qualification.os, "write", side_effect=[hello_written, written]
            ) as write,
            patch.object(
                qualification.select,
                "select",
                return_value=([42] if ready else [], [], []),
            ),
        ):
            try:
                if request_debug:
                    return qualification.observe_hello(
                        boot, Path("/controller"), request_debug=True
                    )
                return qualification.observe_hello(boot, Path("/controller"))
            finally:
                transport.assert_called_once_with(Path("/controller"))
                close.assert_called_once_with(42)
                valid = (
                    ready
                    and len(packet) == 48
                    and struct.unpack("<12I", packet)[:2] == (1, 48)
                    and struct.unpack("<12I", packet)[5] == 0
                    and struct.unpack("<12I", packet)[2:4] == (2, 1)
                )
                if request_debug and valid:
                    expected = [
                        call(42, struct.pack("<12I", 2, 48, 2, 1, 0, 3, *([0] * 6)))
                    ]
                    if hello_written == 48 and command_packet == struct.pack(
                        "<2I", 11, 8
                    ):
                        expected.append(call(42, struct.pack("<3I", 12, 12, 2)))
                    self.assertEqual(write.call_args_list, expected)
                else:
                    write.assert_not_called()

    def test_mode_zero_is_observed_without_reply(self):
        result = self.observe()
        self.assertEqual(result["mode"], 0)
        self.assertEqual(result["response_bytes"], 0)

    def test_debug_request_sends_only_one_mode_switch_without_reading_memory(self):
        result = self.observe(request_debug=True)
        self.assertEqual(result["mode"], 0)
        self.assertEqual(result["response_bytes"], 60)
        self.assertTrue(result["command_ready"])
        self.assertEqual(result["requested_mode"], 2)

    def test_partial_debug_request_is_not_retried(self):
        with self.assertRaises(boot.BootFailure):
            self.observe(request_debug=True, written=4)

    def test_partial_command_response_is_not_retried(self):
        with self.assertRaises(boot.BootFailure):
            self.observe(request_debug=True, hello_written=4)

    def test_unsupported_protocol_version_never_changes_mode(self):
        for version, compatible in ((3, 1), (2, 0), (1, 1)):
            fields = [1, 48, version, compatible, 0, 0, 0, 0, 0, 0, 0, 0]
            with (
                self.subTest(version=version, compatible=compatible),
                self.assertRaises(boot.BootFailure),
            ):
                self.observe(fields=fields, request_debug=True)

    def test_invalid_command_ready_never_sends_the_mode_switch(self):
        for packet in (b"short", struct.pack("<2I", 9, 8), struct.pack("<2I", 11, 16)):
            with self.subTest(packet=packet), self.assertRaises(boot.BootFailure):
                self.observe(request_debug=True, command_packet=packet)

    def test_debug_other_modes_and_malformed_hello_are_not_qualification(self):
        base = [1, 48, 2, 1, 0, 0, 0, 0, 0, 0, 0, 0]
        for index, value in ((0, 2), (1, 49), (5, 1), (5, 2), (5, 3)):
            fields = base.copy()
            fields[index] = value
            for request_debug in (False, True):
                with (
                    self.subTest(index=index, value=value, request_debug=request_debug),
                    self.assertRaises(boot.BootFailure),
                ):
                    self.observe(fields=fields, request_debug=request_debug)
        with self.assertRaises(boot.BootFailure):
            self.observe(packet=b"short")
        with self.assertRaises(boot.BootFailure):
            self.observe(ready=False)


class WorkflowTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.temp.cleanup)
        self.state = Path(self.temp.name)
        self.events = []
        self.fault = None

    def qualify(self, request_debug=False, transfer_results=None):
        events = self.events
        state = self.state
        fault = self.fault
        devices = []
        results = iter(transfer_results) if transfer_results is not None else None

        class Device(boot.Rc2Device):
            def __init__(self, lock_fd):
                self.lock_fd = lock_fd
                self.controller = state / "mhi0"
                self.controller.mkdir(exist_ok=True)
                devices.append(self)

            def guard(self):
                events.append("guard")
                boot.require(fault != "off", "Cellular is off")

            def reset(self):
                events.append("reset")
                boot.require(
                    getattr(self, "held_fd", None) is None, "HELLO lease not closed"
                )
                boot.require(fault != "reset", "Reset failed")
                for suffix in ("IP_HW0", "EFS"):
                    (self.controller / (self.controller.name + "_" + suffix)).mkdir()

            def wait_transport(self):
                events.append("fresh")
                os.close(self.transport_fd)
                self.transport_fd = None

            def transfer(self):
                events.append("manifest")
                if getattr(self, "held_fd", None) is not None:
                    os.fstat(self.held_fd)
                    events.append("held channel")
                if results is not None:
                    result = next(results)
                    if result == 0:
                        for suffix in ("IP_HW0", "EFS"):
                            (
                                self.controller / (self.controller.name + "_" + suffix)
                            ).mkdir(exist_ok=True)
                    return result
                return 1 if fault == "transfer" else 0

            def verify_mission(self):
                events.append("Mission")
                super().verify_mission()

        core = SimpleNamespace(**vars(boot))
        core.Rc2Device = Device
        core.STATE = state
        with (
            patch.object(boot, "STATE", state),
            patch.object(boot, "transport", return_value=(state, 42)),
            patch.object(qualification, "wait_inhibitor"),
            patch.object(
                qualification,
                "open_hello",
                side_effect=lambda *_, **__: (
                    os.open(state, os.O_RDONLY | os.O_DIRECTORY),
                    {"mode": 0, "response_bytes": 60, "command_ready": True},
                ),
            ) as open_hello,
            patch.object(
                qualification,
                "observe_hello",
                side_effect=lambda *_, **__: {"mode": 0, "response_bytes": 0},
            ) as observe,
        ):
            try:
                if request_debug:
                    qualification.qualify(core, request_debug=True)
                else:
                    qualification.qualify(core)
            finally:
                for device in devices:
                    if getattr(device, "transport_fd", None) is not None:
                        os.close(device.transport_fd)
                        device.transport_fd = None
                if fault == "off":
                    observe.assert_not_called()
                    open_hello.assert_not_called()

    def test_real_admission_is_labelled_and_mission_updated(self):
        self.qualify()
        receipt = json.loads((self.state / "reset-attempt.json").read_text())
        self.assertEqual(
            receipt["reason"], "controlled held image-transfer HELLO qualification"
        )
        self.assertEqual(receipt["method"], "rc2-power-cycle")
        self.assertEqual(receipt["phase"], "Mission confirmed")
        self.assertEqual(receipt["attempts"], 1)
        self.assertEqual(self.events.count("reset"), 1)
        self.assertLess(self.events.index("fresh"), self.events.index("manifest"))
        with self.assertRaises(boot.BootFailure):
            self.qualify()
        self.assertEqual(self.events.count("reset"), 1)

    def test_debug_request_requires_the_real_loader_status_before_reset(self):
        self.qualify(request_debug=True, transfer_results=[75, 0])
        receipt = json.loads((self.state / "reset-attempt.json").read_text())
        self.assertEqual(receipt["reason"], "validated Sahara debug HELLO")
        self.assertEqual(receipt["phase"], "Mission confirmed")
        self.assertLess(self.events.index("manifest"), self.events.index("reset"))
        self.assertEqual(self.events.count("reset"), 1)
        self.assertEqual(self.events.count("held channel"), 1)

    def test_ignored_debug_request_does_not_fabricate_recovery(self):
        with self.assertRaisesRegex(boot.BootFailure, "did not enter debug mode"):
            self.qualify(request_debug=True, transfer_results=[0])
        self.assertNotIn("reset", self.events)
        self.assertFalse((self.state / "reset-attempt.json").exists())

    def test_failed_debug_request_does_not_admit_reset(self):
        with self.assertRaises(boot.BootFailure):
            self.qualify(request_debug=True, transfer_results=[1])
        self.assertNotIn("reset", self.events)
        self.assertFalse((self.state / "reset-attempt.json").exists())

    def test_manual_off_blocks_before_read_or_reset(self):
        self.fault = "off"
        with self.assertRaises(boot.BootFailure):
            self.qualify()
        self.assertNotIn("reset", self.events)
        self.assertFalse((self.state / "reset-attempt.json").exists())

    def test_manual_off_blocks_the_debug_handshake_too(self):
        self.fault = "off"
        with self.assertRaises(boot.BootFailure):
            self.qualify(request_debug=True, transfer_results=[75, 0])
        self.assertNotIn("reset", self.events)

    def test_failed_reset_preserves_consumed_admission_without_transfer(self):
        self.fault = "reset"
        with self.assertRaises(boot.BootFailure):
            self.qualify()
        self.assertNotIn("manifest", self.events)
        self.assertTrue((self.state / "reset-attempt.json").exists())
        self.assertNotIn(
            "phase", json.loads((self.state / "reset-attempt.json").read_text())
        )

    def test_failed_transfer_never_publishes_mission(self):
        self.fault = "transfer"
        with self.assertRaises(boot.BootFailure):
            self.qualify()
        self.assertNotIn("Mission", self.events)
        self.assertNotIn(
            "phase", json.loads((self.state / "reset-attempt.json").read_text())
        )


class InhibitorTests(unittest.TestCase):
    def check(self, entry):
        def immediate(probe, seconds, description):
            boot.require(probe(), description)

        with (
            patch.object(qualification.socket, "gethostname", return_value="test-phone"),
            patch.object(boot, "bounded_wait", side_effect=immediate),
            patch.object(
                boot,
                "read_command",
                side_effect=[
                    "ActiveState=active\nMainPID=42",
                    json.dumps({"type": "a(ssssuu)", "data": [[entry]]}),
                ],
            ),
        ):
            qualification.wait_inhibitor(boot)

    def test_live_blocking_lease_matches_the_exact_unit_pid(self):
        self.check(["sleep", "test-phone-builder", "test", "block", 0, 42])

    def test_other_owner_pid_mode_or_user_is_not_the_test_lease(self):
        for index, value in (
            (0, "idle"),
            (1, "other"),
            (3, "delay"),
            (4, 1000),
            (5, 43),
        ):
            entry = ["sleep", "test-phone-builder", "test", "block", 0, 42]
            entry[index] = value
            with self.subTest(index=index), self.assertRaises(boot.BootFailure):
                self.check(entry)


class PersistentAdmissionTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.armed = self.root / "armed.json"
        self.armed.write_text('{"classification":"fixture"}\n')

    def test_consumption_is_retained_before_disarming(self):
        qualification.consume_file(self.armed)
        self.assertFalse(self.armed.exists())
        self.assertEqual(
            (self.root / "consumed.json").read_text(),
            '{"classification":"fixture"}\n',
        )
        self.armed.write_text("next attempt")
        with self.assertRaises(FileExistsError):
            qualification.consume_file(self.armed)
        self.assertTrue(self.armed.exists())

    def test_interruption_before_disarming_cannot_repeat_consumption(self):
        with (
            patch.object(Path, "unlink", side_effect=OSError("interrupted")),
            self.assertRaises(OSError),
        ):
            qualification.consume_file(self.armed)
        self.assertTrue(self.armed.exists())
        self.assertTrue((self.root / "consumed.json").exists())
        with self.assertRaises(FileExistsError):
            qualification.consume_file(self.armed)

    def test_no_admission_preserves_ordinary_boot(self):
        self.armed.unlink()
        with patch.object(qualification, "ADMISSION", self.root):
            self.assertFalse(qualification.take_admission(boot))

    def admission(self, fault=None, request_debug=False):
        system = self.root / "system"
        system.mkdir(exist_ok=True)
        boot_id = self.root / "boot"
        boot_id.write_text("new")
        self.armed.chmod(0o600)
        value = {
            "version": 1,
            "classification": (
                "controlled debug request"
                if request_debug
                else "controlled held startup"
            ),
            "kernel": boot.KERNEL,
            "prior_boot": "old",
            "system": str(system),
        }
        replacements = {
            "old-boot": ("prior_boot", "new"),
            "kernel": ("kernel", "other"),
            "system": ("system", "other"),
            "classification": ("classification", "other"),
        }
        if fault in replacements:
            key, replacement = replacements[fault]
            value[key] = replacement
        self.armed.write_text(json.dumps(value))
        actual_stat = Path.stat

        def private_stat(path, *args, **kwargs):
            info = actual_stat(path, *args, **kwargs)
            if path in (self.root, self.armed):
                fields = list(info)
                fields[4] = 1000 if fault == "owner" else 0
                return os.stat_result(fields)
            return info

        def mapped(value):
            mapping = {
                "/proc/sys/kernel/random/boot_id": boot_id,
                "/run/current-system": system,
                "/run/booted-system": system,
                "/nix/var/nix/profiles/system": system,
            }
            return mapping.get(str(value), Path(value))

        with (
            patch.object(qualification, "ADMISSION", self.root),
            patch.object(qualification, "DEBUG_ADMISSION", self.root),
            patch.object(qualification, "Path", side_effect=mapped),
            patch.object(Path, "stat", private_stat),
        ):
            return qualification.take_admission(boot, request_debug=request_debug)

    def test_debug_request_requires_its_own_private_admission(self):
        self.assertTrue(self.admission(request_debug=True))

    def test_private_new_boot_and_exact_generation_consume_once(self):
        self.assertTrue(self.admission())
        self.assertFalse(self.armed.exists())
        self.assertTrue((self.root / "consumed.json").exists())

    def test_wrong_owner_boot_kernel_generation_or_classification_is_not_consumed(self):
        for fault in ("owner", "old-boot", "kernel", "system", "classification"):
            with self.subTest(fault=fault), self.assertRaises(boot.BootFailure):
                self.admission(fault)
            self.assertTrue(self.armed.exists())
            self.assertFalse((self.root / "consumed.json").exists())

    def test_later_boot_calls_the_ordinary_supervisor(self):
        core = SimpleNamespace(BootFailure=boot.BootFailure, main=Mock())
        spec = SimpleNamespace(loader=SimpleNamespace(exec_module=Mock()))
        with (
            patch.object(qualification.os, "umask"),
            patch.object(qualification.sys, "argv", ["qualification"]),
            patch.object(qualification, "take_admission", return_value=False),
            patch.object(
                qualification.importlib.util,
                "spec_from_file_location",
                return_value=spec,
            ),
            patch.object(
                qualification.importlib.util, "module_from_spec", return_value=core
            ),
            patch.object(qualification, "qualify") as held,
        ):
            qualification.main()
            core.main.assert_called_once()
            held.assert_not_called()
            self.assertEqual(qualification.sys.argv[1:], ["--rc2-recovery"])


if __name__ == "__main__":
    unittest.main()

"""Fresh provider invocations and real ACK parser, including finite exit."""

from dataclasses import asdict, FrozenInstanceError
import unittest
from unittest.mock import patch

import boot
import provider
import test_firmware as firmware_fixture
from test_kernel_control import raw
from test_runtime import missed_log, module_log


class ProviderTests(unittest.TestCase):
    def setUp(self):
        firmware_fixture.FirmwareTests.setUp(self)
        self.status_path.write_bytes(raw(self.ready))
        self.boot_id = self.root / "boot-id"
        self.boot_id.write_text("11111111-1111-1111-1111-111111111111\n")
        self.now_us = 10_000_000
        self.service = dict(InvocationID="", MainPID="0", ControlPID="0",
            ActiveState="inactive", SubState="dead", Result="success",
            ExecMainPID="0", ExecMainCode="0", ExecMainStatus="0",
            ExecMainStartTimestampMonotonic="0", ControlGroup="")
        self.commands = []
        self.log = module_log()
        self.after_log = None
        for module, name, value in (
            (provider, "BOOT_ID", self.boot_id),
            (provider, "CGROUP", self.root / "cgroup"),
            (provider.time, "monotonic_ns", lambda: self.now_us * 1000),
            (boot, "read_command", self.command),
        ):
            stub = patch.object(module, name, value)
            stub.start()
            self.addCleanup(stub.stop)

    def command(self, argv):
        self.commands.append(list(argv))
        if argv[0] == "systemctl":
            self.assertEqual(argv[:3], ["systemctl", "show", "embedded-sdx55-runtime.service"])
            return "\n".join(key + "=" + value for key, value in self.service.items())
        self.assertEqual(argv[0], "journalctl")
        self.assertIn("_SYSTEMD_INVOCATION_ID=" + "a" * 32, argv)
        if self.after_log:
            self.after_log()
        return self.log

    def started(self):
        self.now_us = 11_000_000
        self.service.update(InvocationID="a" * 32, MainPID="42", ExecMainPID="42",
            ActiveState="active", SubState="running", ExecMainCode="0",
            ExecMainStartTimestampMonotonic="10500000",
            ControlGroup="/system.slice/embedded-sdx55-runtime.service")

    def completed(self):
        self.service.update(MainPID="0", ControlPID="0", ActiveState="active",
                            SubState="exited", ExecMainCode="1", ExecMainStatus="0")

    def owner(self):
        attempt = provider.admit(1)
        self.started()
        return provider.pin(attempt)

    def test_current_invocation_completed_elf_reads_create_only_provider_receipt(self):
        owner = self.owner()
        receipt = provider.acknowledge(owner)
        self.assertEqual(receipt.owner, owner)
        self.assertEqual(receipt.module_sha256, boot.MODULE_SHA256)
        self.assertEqual(receipt.acknowledged_bytes, 603100)
        self.assertEqual(receipt.generation, 1)
        self.assertTrue(all(c[0] in ("systemctl", "journalctl") for c in self.commands))
        with self.assertRaises(FrozenInstanceError):
            receipt.generation = 2

    def test_admission_requires_quiesced_previous_provider(self):
        self.started()
        with self.assertRaisesRegex(boot.BootFailure, "quiesc"):
            provider.admit(1)

    def test_completed_unit_with_a_remaining_cgroup_process_is_not_quiesced(self):
        self.started()
        self.completed()
        group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        group.mkdir(parents=True)
        (group / "cgroup.procs").write_text("99\n")
        with self.assertRaisesRegex(boot.BootFailure, "quiesc"):
            provider.admit(1)

    def test_same_old_invocation_cannot_be_pinned_as_new_generation(self):
        self.service["InvocationID"] = "a" * 32
        attempt = provider.admit(1)
        self.started()
        with self.assertRaisesRegex(boot.BootFailure, "fresh"):
            provider.pin(attempt)

    def test_unstarted_invocation_is_pending_without_reading_old_logs(self):
        attempt = provider.admit(1)
        self.assertIsNone(provider.pin(attempt))
        self.assertFalse(any(c[0] == "journalctl" for c in self.commands))

    def test_process_start_must_follow_durable_generation_admission(self):
        attempt = provider.admit(1)
        self.started()
        self.service["ExecMainStartTimestampMonotonic"] = "9999999"
        with self.assertRaisesRegex(boot.BootFailure, "fresh"):
            provider.pin(attempt)

    def test_partial_missing_or_uncompleted_elf_ranges_stay_pending(self):
        owner = self.owner()
        for value in (module_log().split("request opcode=")[0],
                      module_log().replace("acked_bytes=52 ", "acked_bytes=51 "),
                      module_log().replace("RRQ result=1", "RRQ result=2"), ""):
            self.log = value
            with self.subTest(log=value[:35]):
                self.assertIsNone(provider.acknowledge(owner))

    def test_wrong_or_duplicate_advertisements_never_create_receipt(self):
        owner = self.owner()
        for value in (module_log().replace(boot.MODULE_SHA256, "f" * 64),
                      module_log() + module_log()):
            self.log = value
            with self.assertRaises(boot.BootFailure):
                provider.acknowledge(owner)

    def test_only_completed_verified_window_can_report_missed_module(self):
        owner = self.owner()
        self.now_us = 132_000_000
        self.log = missed_log()
        self.assertIsNone(provider.observe(owner))
        self.completed()
        self.assertEqual(provider.observe(owner), provider.MissedModule(owner, 131073))
        self.assertIsNone(provider.acknowledge(owner))
        for command in self.commands:
            if command[0] == "journalctl":
                self.assertIn("_PID=42", command)
                self.assertIn("_TRANSPORT=stdout", command)
        for log in (missed_log().replace("131073", "130999"),
                    missed_log().replace("131073", "140000"),
                    missed_log().replace("module_requests=0", "module_requests=1"),
                    missed_log().replace("hw_ack=1", "hw_ack=0"),
                    missed_log().replace("runtime window", "request opcode=1 path=" +
                                         boot.MODULE + " bytes=100\nruntime window"),
                    missed_log().split("runtime closed")[0],
                    missed_log() + "runtime closed"):
            with self.subTest(log=log):
                self.log = log
                self.assertIsNone(provider.observe(owner))

    def test_unverified_listener_cannot_authorize_a_reset(self):
        owner = self.owner()
        self.now_us = 132_000_000
        self.completed()
        for suffix in ("", " listener_empty=0"):
            with self.subTest(suffix=suffix):
                self.log = missed_log().replace(" listener_empty=1", suffix)
                self.assertIsNone(provider.observe(owner))

    def test_normal_finite_exit_after_ack_is_accepted(self):
        owner = self.owner()
        self.after_log = self.completed
        self.assertIsNotNone(provider.acknowledge(owner))
        self.assertEqual(self.service["MainPID"], "0")
        self.assertIsNotNone(provider.acknowledge(owner))

    def test_fresh_worker_can_complete_before_pin_after_coordinator_restart(self):
        attempt = provider.admit(1)
        self.started()
        self.completed()
        owner = provider.pin(attempt)
        restored = provider.restore_owner(asdict(owner))
        self.assertEqual(restored, owner)
        self.assertIsNotNone(provider.acknowledge(restored))

    def test_failed_or_killed_worker_never_qualifies_even_with_full_ack_log(self):
        owner = self.owner()
        self.completed()
        for changes in (dict(Result="exit-code", ExecMainStatus="1"),
                        dict(ExecMainCode="2"), dict(ActiveState="failed"),
                        dict(ControlPID="43")):
            original = dict(self.service)
            self.service.update(changes)
            with self.subTest(changes=changes), self.assertRaises(boot.BootFailure):
                provider.acknowledge(owner)
            self.service = original

    def test_pid_reuse_invocation_or_start_time_change_does_not_rebind(self):
        owner = self.owner()
        for changes in (dict(InvocationID="b" * 32), dict(MainPID="43"),
                        dict(ExecMainPID="43"),
                        dict(ExecMainStartTimestampMonotonic="10500001")):
            original = dict(self.service)
            self.service.update(changes)
            with self.subTest(changes=changes), self.assertRaises(boot.BootFailure):
                provider.acknowledge(owner)
            self.service = original

    def test_generation_change_before_or_during_ack_prevents_receipt(self):
        owner = self.owner()
        for during in (False, True):
            def change():
                self.status_path.write_bytes(raw(dict(self.ready, generation=2,
                    context_generation=2, power_up_generation=2, start_generation=2)))
            self.status_path.write_bytes(raw(self.ready))
            self.after_log = change if during else None
            if not during:
                change()
            with self.subTest(during=during), self.assertRaises(boot.BootFailure):
                provider.acknowledge(owner)

    def test_boot_or_kernel_change_does_not_reuse_owner(self):
        owner = self.owner()
        original = self.boot_id.read_text()
        self.boot_id.write_text("22222222-2222-2222-2222-222222222222\n")
        with self.assertRaises(boot.BootFailure):
            provider.acknowledge(owner)
        self.boot_id.write_text(original)
        with patch.object(boot, "KERNEL", "/other/kernel"), self.assertRaises(boot.BootFailure):
            provider.acknowledge(owner)

    def test_service_schema_and_numeric_properties_are_exact(self):
        for key, value in (("MainPID", "01"), ("MainPID", "-1"),
                           ("ExecMainStartTimestampMonotonic", "1.0"),
                           ("InvocationID", "bad"), ("unknown", "extra")):
            original = dict(self.service)
            self.service[key] = value
            with self.subTest(key=key), self.assertRaises(boot.BootFailure):
                provider.admit(1)
            self.service = original

    def test_malformed_kernel_status_has_a_typed_failure_without_service_effects(self):
        self.status_path.write_bytes(b'{"version":1,"runtime":true}')
        with self.assertRaisesRegex(boot.BootFailure, "status"):
            provider.admit(1)
        self.assertEqual(self.commands, [])

    def test_restored_owner_refuses_extra_fields_and_numeric_coercions(self):
        owner = self.owner()
        original = asdict(owner)
        for value in (dict(original, pid=True), dict(original, extra="no"),
                      dict(original, started_us=1.0)):
            with self.subTest(value=value), self.assertRaises(boot.BootFailure):
                provider.restore_owner(value)
        value = asdict(owner)
        value["attempt"]["generation"] = True
        with self.assertRaises(boot.BootFailure):
            provider.restore_owner(value)


if __name__ == "__main__":
    unittest.main()

"""Real journal, systemd protocol and descendant-cgroup recovery boundaries."""

import json
import os
import subprocess
import sys
import unittest
from unittest.mock import patch

import boot
import kernel_control
import provider
import recovery
import services
from test_kernel_control import SAMPLES, raw
import test_provider as fixture


class ServiceTests(unittest.TestCase):
    def setUp(self):
        fixture.ProviderTests.setUp(self)
        self.unit = "oneplus8-ims.service"
        self.job = [0, "/"]
        self.reply = {"type": "o", "data": ["/org/freedesktop/systemd1/job/12"]}
        self.enabled = True
        self.commands = []
        self.call_hook = None
        self.stack = None
        self.mm_present = False
        self.mm_owner = None
        self.mm_pid = None
        self.status_path.write_bytes(raw(self.ready))
        self.journal = services.ServiceJournal(self.state / "operational.json", owner_uid=os.getuid())
        for module, name, value in (
            (boot, "read_command", self.read_command),
            (boot, "command", self.command),
            (boot, "desired_enabled", lambda: self.enabled),
            (services.recovery, "BOOT_ID", self.boot_id),
            (services, "IMS_STATE", self.root / "ims"),
        ):
            stub = patch.object(module, name, value)
            stub.start()
            self.addCleanup(stub.stop)

    def read_command(self, argv):
        self.commands.append(list(argv))
        if argv[0] == "systemctl":
            if self.stack is not None:
                return "\n".join(key + "=" + value for key, value in self.stack[argv[2]].items())
            self.assertEqual(argv[:3], ["systemctl", "show", self.unit])
            return "\n".join(key + "=" + value for key, value in self.service.items())
        if argv[-3:] == ["NameHasOwner", "s", "org.freedesktop.ModemManager1"]:
            return json.dumps({"type": "b", "data": [self.mm_present]})
        if argv[-3:] == ["GetNameOwner", "s", "org.freedesktop.ModemManager1"]:
            if self.mm_owner is None:
                raise boot.BootFailure("The bus name has no owner")
            return json.dumps({"type": "s", "data": [self.mm_owner]})
        if argv[-3:] == ["GetConnectionUnixProcessID", "s", self.mm_owner]:
            pid = int(self.service["ExecMainPID"]) if self.mm_pid is None else self.mm_pid
            return json.dumps({"type": "u", "data": [pid]})
        self.assertEqual(argv[-2:], ["org.freedesktop.systemd1.Unit", "Job"])
        return json.dumps({"type": "(uo)", "data": self.job})

    def command(self, argv, timeout, capture=False, pass_fds=()):
        self.commands.append(list(argv))
        self.assertEqual(pass_fds, (self.lock.fileno(),))
        current = self.journal.read()
        self.assertEqual(current["phase"], "service-dispatch")
        self.assertEqual(current["details"]["service_action"]["unit"], self.unit)
        action = current["details"]["service_action"]["action"]
        mode = "replace" if action == "stop" and "@" in self.unit else "fail"
        self.assertEqual(argv[-4:], ["StartUnit" if action == "start" else "StopUnit",
                                    "ss", self.unit, mode])
        if self.call_hook:
            self.call_hook()
        return 0, json.dumps(self.reply)

    def started(self, **changes):
        fixture.ProviderTests.started(self)
        self.service["ControlGroup"] = "/system.slice/" + self.unit
        self.service.update(changes)

    def retired(self):
        value = dict(self.ready, phase="old-retired", generation=2,
            context_generation=1, source_generation=1, handoff_generation=2,
            retired_generation=1, joined_generation=1, result=0,
            reset_attempted=True, effect_consumed=True, dma_fenced=True,
            old_retired=True, retirement_verified=True, blocked=True,
            requested=False, transport_ready=False, irqs_enabled=False)
        self.status_path.write_bytes(raw(value))

    def ticket(self, action="start", generation=1):
        return services.admit(self.unit, action, generation, timeout=100)

    def dispatched(self):
        ticket = self.ticket()
        services.dispatch(ticket, self.journal, self.lock.fileno())
        return ticket

    def test_start_is_durable_before_one_fail_mode_manager_call(self):
        ticket = self.dispatched()
        self.assertEqual(self.journal.read()["details"]["service_job"], 12)
        with self.assertRaisesRegex(boot.BootFailure, "Unresolved"):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)
        self.assertEqual(services.ServiceTicket.from_record(ticket.record()), ticket)

    def test_active_old_invocation_or_pending_job_cannot_be_admitted(self):
        self.started()
        with self.assertRaises(boot.BootFailure):
            self.ticket()
        self.service.update(MainPID="0", ControlPID="0", ActiveState="inactive", SubState="dead")
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        with self.assertRaisesRegex(boot.BootFailure, "job"):
            self.ticket()

    def test_stop_requires_actual_retirement_not_a_missing_daemon(self):
        with self.assertRaisesRegex(boot.BootFailure, "retir"):
            self.ticket("stop", 1)
        self.retired()
        ticket = self.ticket("stop", 2)
        self.assertEqual(ticket.action, "stop")
        self.assertEqual(ticket.attempt.generation, 2)

    def test_off_blocks_new_service_start_but_allows_already_fenced_cleanup(self):
        self.enabled = False
        with self.assertRaises(recovery.IntentOff):
            self.ticket()
        self.retired()
        self.assertEqual(self.ticket("stop", 2).action, "stop")

    def test_already_consumed_firmware_can_finish_safe_off_cleanup(self):
        self.enabled = False
        for unit in ("embedded-sdx55-efs-service.service", "embedded-sdx55-runtime.service",
                     "embedded-sdx55-online.service"):
            self.unit = unit
            self.assertEqual(self.ticket().unit, unit)
        self.enabled = None
        with self.assertRaises(boot.BootFailure):
            self.ticket()

    def test_live_intent_is_checked_again_after_durable_admission(self):
        ticket = self.ticket()
        self.enabled = False
        with self.assertRaises(recovery.IntentOff):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))

    def test_current_generation_is_rechecked_at_effect_and_receipt_boundaries(self):
        ticket = self.ticket()
        self.status_path.write_bytes(raw(dict(self.ready, generation=2, context_generation=2,
            start_generation=2, power_up_generation=2)))
        with self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))
        self.status_path.write_bytes(raw(self.ready))
        # The unexecuted admission remains a durable unknown, rather than being erased.
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_pending_or_activating_service_is_not_completed(self):
        ticket = self.dispatched()
        self.started(ActiveState="activating", SubState="start")
        self.assertIsNone(services.finish(ticket, self.journal))
        self.service["ActiveState"] = "active"
        self.service["SubState"] = "running"
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        self.assertIsNone(services.finish(ticket, self.journal))
        self.job = [0, "/"]
        receipt = services.finish(ticket, self.journal)
        self.assertEqual(receipt.invocation, "a" * 32)
        self.assertEqual(receipt.generation, 1)
        self.assertEqual(self.journal.read()["phase"], "service-applied")

    def test_manager_waits_for_its_bus_owner_before_publishing_start_receipt(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        self.assertIsNone(services.finish(ticket, self.journal))
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")
        self.mm_owner = ":1.82"
        receipt = services.finish(ticket, self.journal)
        self.assertEqual(receipt.pid, int(self.service["ExecMainPID"]))
        self.assertEqual(self.journal.read()["phase"], "service-applied")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)

    def test_manager_does_not_adopt_another_process_bus_name(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        self.mm_owner, self.mm_pid = ":1.82", 43
        with self.assertRaisesRegex(boot.BootFailure, "process differ"):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_manager_rejects_malformed_owner_and_pid_replies(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        for owner, pid in (("", 42), ("org.freedesktop.ModemManager1", 42),
                           (":1.82", True), (":1.82", "42"), (":1.82", 0),
                           (":1.82", 1 << 32)):
            self.mm_owner, self.mm_pid = owner, pid
            with self.subTest(owner=owner, pid=pid), self.assertRaises(boot.BootFailure):
                services.finish(ticket, self.journal)
            self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_manager_name_replacement_cannot_publish_receipt(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        self.mm_owner = ":1.82"
        read_command = self.read_command

        def replacing_owner(argv):
            text = read_command(argv)
            if "GetConnectionUnixProcessID" in argv:
                self.mm_owner = ":1.83"
            return text

        with patch.object(boot, "read_command", replacing_owner):
            self.assertIsNone(services.finish(ticket, self.journal))
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_manager_process_replacement_during_bus_read_cannot_publish_receipt(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        self.mm_owner = ":1.82"
        read_command = self.read_command

        def replacing_process(argv):
            text = read_command(argv)
            if "GetConnectionUnixProcessID" in argv:
                self.service["InvocationID"] = "b" * 32
            return text

        with patch.object(boot, "read_command", replacing_process), self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_manager_without_bus_owner_expires_without_replaying_start(self):
        self.unit = services.unit("ModemManager.service", 1, "1" * 32)
        ticket = self.dispatched()
        self.started()
        self.now_us = ticket.deadline_us + 1
        with self.assertRaisesRegex(boot.BootFailure, "deadline"):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)

    def test_old_or_too_early_invocation_cannot_be_rebound(self):
        self.service["InvocationID"] = "a" * 32
        ticket = self.dispatched()
        self.started()
        with self.assertRaisesRegex(boot.BootFailure, "fresh"):
            services.finish(ticket, self.journal)
        self.service["InvocationID"] = "b" * 32
        self.service["ExecMainStartTimestampMonotonic"] = str(ticket.attempt.not_before_us - 1)
        with self.assertRaisesRegex(boot.BootFailure, "fresh"):
            services.finish(ticket, self.journal)

    def test_deadline_cannot_admit_a_late_start_or_hide_an_unknown_job(self):
        ticket = self.dispatched()
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        self.now_us = ticket.deadline_us + 1
        with self.assertRaisesRegex(boot.BootFailure, "deadline"):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_known_failed_job_is_settled_without_hardware_recovery(self):
        ticket = self.dispatched()
        self.started(ActiveState="failed", SubState="failed", MainPID="0",
                     Result="exit-code", ExecMainCode="1", ExecMainStatus="1")
        with self.assertRaises(services.ServiceRejected):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-rejected")
        # A new service attempt is permitted; no kernel reset or APN effect.
        next_ticket = self.ticket()
        self.assertEqual(next_ticket.attempt.previous_invocation, "a" * 32)

    def test_off_after_an_admitted_start_does_not_erase_completed_owner_observation(self):
        ticket = self.dispatched()
        self.started()
        self.enabled = False
        receipt = services.finish(ticket, self.journal)
        self.assertEqual(receipt.generation, 1)
        self.assertEqual(self.journal.read()["phase"], "service-applied")
        with self.assertRaises(recovery.IntentOff):
            self.ticket()

    def test_late_completion_can_be_observed_without_replaying_an_effect(self):
        ticket = self.dispatched()
        self.started()
        self.now_us = ticket.deadline_us + 1
        self.assertEqual(services.finish(ticket, self.journal).invocation, "a" * 32)
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)

    def test_actual_service_start_after_deadline_never_becomes_readiness(self):
        ticket = self.dispatched()
        self.started(ExecMainStartTimestampMonotonic=str(ticket.deadline_us + 1))
        self.now_us = ticket.deadline_us + 2
        with self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_failed_job_keeps_ownership_until_its_descendants_are_joined(self):
        ticket = self.dispatched()
        self.started(ActiveState="failed", SubState="failed", MainPID="0",
                     Result="exit-code", ExecMainCode="1", ExecMainStatus="1")
        group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        group.mkdir(parents=True)
        (group / "cgroup.events").write_text("populated 1\nfrozen 0\n")
        with self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")
        (group / "cgroup.events").write_text("populated 0\nfrozen 0\n")
        with self.assertRaises(services.ServiceRejected):
            services.finish(ticket, self.journal)
        self.assertEqual(self.journal.read()["phase"], "service-rejected")

    def test_unknown_start_reply_cannot_be_discarded_as_a_failed_job(self):
        ticket = self.ticket()
        self.reply = {}
        with self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        try:
            result = services.finish(ticket, self.journal)
        except services.ServiceRejected:
            self.fail("An unknown manager reply is not a definitive failed job")
        self.assertIsNone(result)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_all_descendant_processes_must_be_joined_for_stop(self):
        self.started()
        self.retired()
        ticket = self.ticket("stop", 2)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        self.service.update(MainPID="0", ControlPID="0", ActiveState="inactive", SubState="dead")
        group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        group.mkdir(parents=True)
        (group / "cgroup.procs").write_text("")
        (group / "cgroup.events").write_text("populated 1\nfrozen 0\n")
        self.assertIsNone(services.finish(ticket, self.journal))
        (group / "cgroup.events").write_text("populated 0\nfrozen 0\n")
        self.assertEqual(services.finish(ticket, self.journal).action, "stop")

    def test_empty_procs_without_population_proof_does_not_certify_join(self):
        self.started()
        group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        group.mkdir(parents=True)
        (group / "cgroup.procs").write_text("")
        self.service.update(MainPID="0", ControlPID="0", ActiveState="inactive", SubState="dead")
        with self.assertRaises(boot.BootFailure):
            self.ticket()

    def test_unit_replacement_during_stop_cannot_certify_the_old_owner(self):
        self.started()
        self.retired()
        ticket = self.ticket("stop", 2)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        self.service.update(InvocationID="b" * 32, MainPID="0", ControlPID="0",
                            ActiveState="inactive", SubState="dead")
        with self.assertRaisesRegex(boot.BootFailure, "owner"):
            services.finish(ticket, self.journal)

    def test_unloaded_stopped_unit_requires_the_pinned_old_cgroup_to_be_empty(self):
        self.started()
        self.retired()
        ticket = self.ticket("stop", 2)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        old_group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        old_group.mkdir(parents=True)
        (old_group / "cgroup.events").write_text("populated 1\nfrozen 0\n")
        self.service.update(InvocationID="", MainPID="0", ControlPID="0",
                            ExecMainPID="0", ExecMainCode="0", ExecMainStatus="0",
                            ExecMainStartTimestampMonotonic="0", ControlGroup="",
                            ActiveState="inactive", SubState="dead")
        self.assertIsNone(services.finish(ticket, self.journal))
        (old_group / "cgroup.events").write_text("populated 0\nfrozen 0\n")
        self.assertEqual(services.finish(ticket, self.journal).action, "stop")

    def test_cleared_current_cgroup_does_not_hide_old_descendants(self):
        self.started()
        self.retired()
        ticket = self.ticket("stop", 2)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        old_group = provider.CGROUP / self.service["ControlGroup"].lstrip("/")
        old_group.mkdir(parents=True)
        (old_group / "cgroup.events").write_text("populated 1\nfrozen 0\n")
        self.service.update(MainPID="0", ControlPID="0", ControlGroup="",
                            ActiveState="inactive", SubState="dead")
        self.assertIsNone(services.finish(ticket, self.journal))

    def test_empty_invocation_with_retained_process_metadata_is_not_unloaded(self):
        self.started()
        self.retired()
        ticket = self.ticket("stop", 2)
        services.dispatch(ticket, self.journal, self.lock.fileno())
        self.service.update(InvocationID="", MainPID="0", ControlPID="0",
                            ActiveState="inactive", SubState="dead", ControlGroup="")
        with self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)

    def test_lost_manager_reply_is_retained_and_never_replayed(self):
        ticket = self.ticket()
        self.reply = {"type": "o", "data": ["/unexpected/12"]}
        with self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertIsNone(self.journal.read()["details"]["service_job"])
        with self.assertRaisesRegex(boot.BootFailure, "Unresolved"):
            self.journal.save("serving", None, {})
        with self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)

    def test_lost_start_reply_can_be_observed_from_a_fresh_completed_owner(self):
        ticket = self.ticket()
        self.reply = {}
        with self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.started()
        self.assertEqual(services.finish(ticket, self.journal).invocation, "a" * 32)

    def test_lost_stop_reply_remains_unknown_even_when_unit_is_inactive(self):
        self.retired()
        ticket = self.ticket("stop", 2)
        self.journal.arm_service(ticket)
        self.assertIsNone(services.finish(ticket, self.journal))
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_unjoined_method_process_never_qualifies_even_a_fresh_owner(self):
        ticket = self.ticket()
        with patch.object(boot, "command", side_effect=boot.UnjoinedChildError("still running")):
            with self.assertRaises(boot.UnjoinedChildError):
                services.dispatch(ticket, self.journal, self.lock.fileno())
        self.started()
        self.assertIsNone(services.finish(ticket, self.journal))
        self.assertFalse(self.journal.read()["details"]["service_call_joined"])

    def test_finite_oneshot_completion_requires_real_success_and_empty_group(self):
        ticket = self.dispatched()
        self.started()
        fixture.ProviderTests.completed(self)
        self.assertEqual(services.finish(ticket, self.journal).pid, 42)

    def test_failure_or_changed_boot_cannot_yield_service_readiness(self):
        ticket = self.dispatched()
        self.started(ActiveState="failed", SubState="failed", Result="exit-code", ExecMainStatus="1")
        with self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)
        self.started()
        self.boot_id.write_text("22222222-2222-2222-2222-222222222222\n")
        with self.assertRaises(boot.BootFailure):
            services.finish(ticket, self.journal)

    def test_effect_cannot_start_after_slow_intent_observation_expires(self):
        ticket = self.ticket()
        def slow_intent():
            self.now_us = ticket.deadline_us + 1
            return True
        with patch.object(boot, "desired_enabled", slow_intent), self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))

    def test_zero_remaining_command_budget_never_launches_a_method(self):
        ticket = self.ticket()
        self.now_us = ticket.deadline_us
        with self.assertRaisesRegex(boot.BootFailure, "deadline"):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))

    def test_context_change_during_intent_read_prevents_manager_effect(self):
        ticket = self.ticket()
        def changing_intent():
            self.status_path.write_bytes(raw(dict(self.ready, generation=2, context_generation=2,
                start_generation=2, power_up_generation=2)))
            return True
        with patch.object(boot, "desired_enabled", changing_intent), self.assertRaises(boot.BootFailure):
            services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))

    def test_service_job_schema_rejects_coercions_mismatched_ids_and_paths(self):
        for job in ([True, "/org/freedesktop/systemd1/job/1"], [1, "/"],
                    [1, "/org/freedesktop/systemd1/job/2"], [0, "/", "extra"]):
            self.job = job
            with self.subTest(job=job), self.assertRaises(boot.BootFailure):
                self.ticket()

    def test_only_explicit_modem_generation_units_are_permitted(self):
        for unit in ("oneplus8-audio-pd.service", "NetworkManager.service", "reboot.target",
                     "../ModemManager.service", "ModemManager.service --now"):
            with self.subTest(unit=unit), self.assertRaises(boot.BootFailure):
                services.admit(unit, "start", 1)
        self.assertFalse(any("StartUnit" in c for c in self.commands))

    def test_invalid_ticket_and_journal_cannot_replace_an_unresolved_service(self):
        ticket = self.dispatched()
        before = self.journal.path.read_bytes()
        for value in (dict(ticket.record(), action="restart"),
                      dict(ticket.record(), deadline_us=True), dict(ticket.record(), extra=1)):
            with self.assertRaises(boot.BootFailure):
                services.ServiceTicket.from_record(value)
        self.status_path.write_bytes(raw(SAMPLES["booting"]))
        kernel_ticket = recovery.prepare_action(kernel_control.Action.START, 1)
        with self.assertRaisesRegex(boot.BootFailure, "Unresolved service"):
            self.journal.arm(kernel_ticket)
        self.assertEqual(self.journal.path.read_bytes(), before)

    def test_failed_atomic_admission_never_calls_the_manager(self):
        ticket = self.ticket()
        with patch.object(recovery.os, "replace", side_effect=OSError("commit failed")):
            with self.assertRaises(OSError):
                services.dispatch(ticket, self.journal, self.lock.fileno())
        self.assertFalse(any("StartUnit" in c for c in self.commands))
        self.assertIsNone(self.journal.read())

    def gate_admission(self):
        ticket = self.ticket()
        self.journal.arm_service(ticket)
        self.journal.call_joined(ticket)
        self.journal.job_submitted(ticket, 12)
        self.started(ActiveState="activating", SubState="condition", MainPID="0",
                     ExecMainPID="0", ControlPID=str(os.getpid()))
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        return ticket

    def test_generation_gate_requires_the_exact_job_and_condition_process(self):
        self.gate_admission()
        with patch.dict(os.environ, INVOCATION_ID="a" * 32):
            services.gate(self.unit, self.journal)
            for changes in (dict(ControlPID=str(os.getpid() + 1)),
                            dict(InvocationID="b" * 32), dict(ActiveState="active")):
                before = dict(self.service)
                self.service.update(changes)
                with self.subTest(changes=changes), self.assertRaises(boot.BootFailure):
                    services.gate(self.unit, self.journal)
                self.service = before
            self.job = [13, "/org/freedesktop/systemd1/job/13"]
            with self.assertRaises(boot.BootFailure):
                services.gate(self.unit, self.journal)

    def test_generation_gate_cannot_be_reused_after_completion(self):
        ticket = self.gate_admission()
        self.job = [0, "/"]
        self.service.update(ControlPID="0", MainPID="42", ExecMainPID="42",
                            ActiveState="active", SubState="running")
        services.finish(ticket, self.journal)
        with patch.dict(os.environ, INVOCATION_ID="a" * 32), self.assertRaises(boot.BootFailure):
            services.gate(self.unit, self.journal)

    def test_generation_gate_rejects_off_and_a_changed_modem(self):
        self.gate_admission()
        with patch.dict(os.environ, INVOCATION_ID="a" * 32):
            self.enabled = False
            with self.assertRaises(recovery.IntentOff):
                services.gate(self.unit, self.journal)
            self.enabled = True
            self.retired()
            with self.assertRaises(boot.BootFailure):
                services.gate(self.unit, self.journal)

    def test_gate_waits_for_durable_manager_reply_without_modifying_the_journal(self):
        ticket = self.gate_admission()
        state = self.journal.read()
        self.journal._write(dict(state, details=dict(state["details"], service_job=None,
                                                     service_call_joined=False)))
        calls = []
        def submitted(_duration):
            calls.append(True)
            self.journal.call_joined(ticket)
            self.journal.job_submitted(ticket, 12)
        with patch.dict(os.environ, INVOCATION_ID="a" * 32), patch.object(services.time, "sleep", submitted):
            services.gate(self.unit, self.journal)
        self.assertEqual(len(calls), 1)
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")

    def test_isolated_gate_rejects_bad_units_and_argument_count_before_state_access(self):
        for arguments in (("--operational-service-gate",),
                          ("--operational-service-gate", "reboot.target"),
                          ("--operational-service-gate", self.unit, "extra")):
            result = subprocess.run([sys.executable, "-I", "-B", boot.__file__, *arguments],
                                    capture_output=True, text=True, timeout=5)
            with self.subTest(arguments=arguments):
                self.assertEqual(result.returncode, 1)
                self.assertIn("Invalid service gate arguments", result.stderr)
                self.assertNotIn("Traceback", result.stderr)

    def retired_stack(self):
        self.retired()
        self.stack = {unit: dict(self.service) for unit in services.STOP_ORDER}
        self.journal.save("old-services-joined", None, {})
        services.IMS_STATE.mkdir(mode=0o700)
        marker = services.IMS_STATE / "unclean"
        marker.touch(mode=0o600)
        return marker

    def test_ims_marker_is_archived_only_after_complete_old_owner_retirement(self):
        marker = self.retired_stack()
        identity = marker.stat().st_ino
        receipt = services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertFalse(marker.exists())
        archive = services.IMS_STATE / ".retired-generation-1.marker"
        self.assertEqual(archive.stat().st_ino, identity)
        self.assertEqual(receipt, services.retire_ims_marker(2, self.journal, self.lock.fileno()))

    def test_ims_marker_is_not_touched_without_the_kernel_dma_fence(self):
        marker = self.retired_stack()
        self.status_path.write_bytes(raw(self.ready))
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())

    def test_ims_marker_is_retained_while_a_service_job_or_bus_owner_remains(self):
        marker = self.retired_stack()
        self.mm_present = True
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.mm_present = False
        self.stack["ModemManager.service"]["ControlPID"] = "99"
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.stack["ModemManager.service"]["ControlPID"] = "0"
        self.job = [12, "/org/freedesktop/systemd1/job/12"]
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())

    def test_ims_marker_cannot_be_retired_while_a_new_start_is_authorized(self):
        marker = self.retired_stack()
        # A pending start is a competing execution grant, even before a PID exists.
        self.status_path.write_bytes(raw(self.ready))
        self.journal.arm_service(self.ticket())
        self.retired()
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())

    def test_ims_archive_recovers_a_crash_between_link_and_unlink(self):
        marker = self.retired_stack()
        archive = services.IMS_STATE / ".retired-generation-1.marker"
        archive.hardlink_to(marker)
        receipt = services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertFalse(marker.exists())
        self.assertTrue(receipt.archived)
        self.assertEqual(archive.stat().st_nlink, 1)

    def test_ims_archive_never_replaces_evidence_or_unlinks_an_unrelated_marker(self):
        marker = self.retired_stack()
        archive = services.IMS_STATE / ".retired-generation-1.marker"
        archive.touch(mode=0o600)
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())
        self.assertNotEqual(marker.stat().st_ino, archive.stat().st_ino)

    def test_ims_marker_with_unknown_contents_permissions_or_symlink_is_retained(self):
        marker = self.retired_stack()
        marker.write_text("unknown schema")
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        marker.write_text("")
        marker.chmod(0o666)
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        marker.unlink()
        marker.symlink_to(self.status_path)
        with self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.is_symlink())

    def test_missing_ims_marker_needs_no_file_creation(self):
        marker = self.retired_stack()
        marker.unlink()
        receipt = services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertFalse(receipt.archived)
        self.assertEqual(list(services.IMS_STATE.iterdir()), [])

    def test_ims_proof_change_after_archiving_preserves_the_live_marker(self):
        marker = self.retired_stack()
        link = services.os.link
        def raced_link(*args, **kwargs):
            link(*args, **kwargs)
            self.mm_present = True
        with patch.object(services.os, "link", raced_link), self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())
        self.assertEqual(marker.stat().st_nlink, 2)

    def test_replaced_ims_directory_cannot_retire_a_new_owner_marker(self):
        marker = self.retired_stack()
        link = services.os.link
        old = services.IMS_STATE.with_name("old-ims")
        def moved_link(*args, **kwargs):
            link(*args, **kwargs)
            services.IMS_STATE.rename(old)
            services.IMS_STATE.mkdir(mode=0o700)
            (services.IMS_STATE / "unclean").touch(mode=0o600)
        with patch.object(services.os, "link", moved_link), self.assertRaises(boot.BootFailure):
            services.retire_ims_marker(2, self.journal, self.lock.fileno())
        self.assertTrue(marker.exists())
        self.assertTrue((old / "unclean").exists())


if __name__ == "__main__":
    unittest.main()

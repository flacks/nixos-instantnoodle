"""Actual journal/write boundaries and kernel-authoritative action reconciliation."""

from dataclasses import FrozenInstanceError, replace
import fcntl
import json
import os
import select
from pathlib import Path
import subprocess
import sys
import unittest
from unittest.mock import patch

import boot
import firmware
import kernel_control
import recovery
import test_firmware as fixture
from test_kernel_control import SAMPLES, raw


class RecoveryTests(unittest.TestCase):
    def setUp(self):
        fixture.FirmwareTests.setUp(self)
        self.boot_id = self.root / "boot-id"
        self.boot_id.write_text("11111111-1111-1111-1111-111111111111\n")
        self.now = 10_000_000_000
        self.enabled = True
        for module, name, value in (
            (recovery, "BOOT_ID", self.boot_id),
            (recovery.time, "monotonic_ns", lambda: self.now),
            (boot, "desired_enabled", lambda: self.enabled),
        ):
            stub = patch.object(module, name, value)
            stub.start()
            self.addCleanup(stub.stop)
        self.store = recovery.ActionJournal(self.state / "operational.json", owner_uid=os.getuid())
        self.control = self.pci / "operational_recovery_control"
        self.control.touch()

    def status(self, **changes):
        value = dict(self.ready, requested=True, blocked=True, transport_ready=False)
        value.update(changes)
        self.status_path.write_bytes(raw(value))
        return kernel_control.parse_status(raw(value))

    def retired(self):
        return self.status(phase="old-retired", generation=2, context_generation=1,
            source_generation=1, handoff_generation=2, retired_generation=1,
            joined_generation=1, result=0, reset_attempted=True,
            effect_consumed=True, dma_fenced=True, old_retired=True,
            retirement_verified=True, irqs_enabled=False)

    def ticket(self):
        self.status()
        return recovery.prepare_action(kernel_control.Action.RECOVER, 1)

    def test_initial_start_and_completed_handback_are_distinct_admissions(self):
        self.status_path.write_bytes(raw(SAMPLES["booting"]))
        first = recovery.prepare_action(kernel_control.Action.START, 1)
        self.assertEqual(first.reason, "cold-start")
        self.retired()
        next_start = recovery.prepare_action(kernel_control.Action.START, 2)
        self.assertEqual(next_start.reason, "handback-start")
        with self.assertRaises(boot.BootFailure):
            recovery.prepare_action(kernel_control.Action.START, 1)

    def test_healthy_transport_or_service_failure_cannot_admit_reset(self):
        self.status_path.write_bytes(raw(self.ready))
        with self.assertRaisesRegex(boot.BootFailure, "hardware"):
            recovery.prepare_action(kernel_control.Action.RECOVER, 1)
        with self.assertRaises(boot.BootFailure):
            recovery.prepare_action(kernel_control.Action.RECOVER, 1, failure="APN rejected")

    def test_current_debug_loader_result_can_admit_unready_startup(self):
        self.status_path.write_bytes(raw(self.loading))
        ticket = recovery.prepare_action(kernel_control.Action.RECOVER, 1,
                                         failure=firmware.TransferFailure(1, boot.DEBUG_MODE))
        self.assertEqual(ticket.reason, "loader-debug")
        for failure in (firmware.TransferFailure(2, boot.DEBUG_MODE),
                        firmware.TransferFailure(1, 1)):
            with self.assertRaises(boot.BootFailure):
                recovery.prepare_action(kernel_control.Action.RECOVER, 1, failure=failure)

    def test_off_cancels_before_admission_without_consuming_an_action(self):
        self.status()
        self.enabled = False
        with self.assertRaises(recovery.IntentOff):
            recovery.prepare_action(kernel_control.Action.RECOVER, 1)
        self.assertIsNone(self.store.read())

    def test_ticket_roundtrip_has_exact_types_and_immutable_snapshot(self):
        ticket = self.ticket()
        self.assertEqual(recovery.ActionTicket.from_record(ticket.record()), ticket)
        with self.assertRaises(FrozenInstanceError):
            ticket.before.generation = 2
        for changes in (dict(expected_generation=True), dict(deadline_ns=1.0),
                        dict(nonce="wrong"), dict(extra="unexpected")):
            with self.subTest(changes=changes), self.assertRaises(boot.BootFailure):
                recovery.ActionTicket.from_record(dict(ticket.record(), **changes))

    def test_unjoined_writer_or_consumed_reset_cannot_be_replayed(self):
        ticket = self.ticket()
        self.assertEqual(recovery.classify(ticket, ticket.before, joined=False), recovery.Resolution.WAIT)
        self.assertEqual(recovery.classify(ticket, ticket.before, joined=True), recovery.Resolution.NOT_APPLIED)
        progress = self.status(phase="resetting", generation=2, source_generation=1,
                               effect_consumed=True, reset_attempted=True, result=-115)
        self.assertEqual(recovery.classify(ticket, progress, joined=False), recovery.Resolution.WAIT)
        self.assertEqual(recovery.classify(ticket, progress, joined=True), recovery.Resolution.WAIT)

    def test_reset_completion_requires_all_retirement_handoff_receipts(self):
        ticket = self.ticket()
        complete = self.retired()
        self.assertEqual(recovery.classify(ticket, complete, joined=True), recovery.Resolution.APPLIED)
        for changes in (dict(dma_fenced=False), dict(retirement_verified=False),
                        dict(old_retired=False), dict(joined_generation=0),
                        dict(handoff_generation=0), dict(result=-5)):
            current = replace(complete, **changes)
            with self.subTest(changes=changes):
                self.assertNotEqual(recovery.classify(ticket, current, joined=True), recovery.Resolution.APPLIED)

    def test_failed_or_stale_consumed_reset_is_unavailable(self):
        ticket = self.ticket()
        complete = self.retired()
        failed = replace(complete, phase="unavailable", result=-5, old_retired=False)
        self.assertEqual(recovery.classify(ticket, failed, joined=True), recovery.Resolution.UNAVAILABLE)
        self.assertEqual(recovery.classify(ticket, replace(complete, generation=3), joined=True), recovery.Resolution.UNAVAILABLE)

    def test_definitive_pre_effect_refusal_can_be_observed_without_replay(self):
        ticket = self.ticket()
        refusal = self.status(source_generation=1, result=-16, reset_attempted=False,
                              effect_consumed=False, abort_result=-61)
        self.assertEqual(recovery.classify(ticket, refusal, joined=True), recovery.Resolution.NOT_APPLIED)
        self.assertEqual(self.control.read_bytes(), b"")

    def test_start_completion_requires_matching_consumed_current_context(self):
        self.retired()
        ticket = recovery.prepare_action(kernel_control.Action.START, 2)
        applied = self.status(phase="starting", generation=2, context_generation=2,
            source_generation=1, start_generation=2, start_attempted=True,
            start_result=0, power_up_generation=2, requested=False, blocked=False)
        self.assertEqual(recovery.classify(ticket, applied, joined=True), recovery.Resolution.APPLIED)
        self.assertEqual(recovery.classify(ticket, replace(applied, start_result=-5), joined=True), recovery.Resolution.REJECTED)
        self.assertEqual(recovery.classify(ticket, replace(applied, start_attempted=False), joined=True), recovery.Resolution.UNAVAILABLE)

    def test_atomic_journal_arms_before_spawn_and_preserves_prior_unknown(self):
        ticket = self.ticket()
        calls = []
        class Child:
            pid = 42
            def poll(self):
                return None
        def popen(argv, **kwargs):
            state = self.store.read()
            self.assertIsNotNone(state, "The action must be durable before spawning a writer")
            self.assertEqual(state["phase"], "kernel-dispatch")
            self.assertEqual(state["ticket"], ticket.record())
            self.assertEqual(kwargs["pass_fds"], (self.lock.fileno(),))
            self.assertTrue(kwargs["start_new_session"])
            self.assertEqual(argv[-4:], [str(self.lock.fileno()), "recover", "1", ticket.nonce])
            calls.append(argv)
            return Child()
        recovery.KernelWorker(ticket, self.store, self.lock.fileno(), popen=popen)
        with self.assertRaisesRegex(boot.BootFailure, "Unresolved"):
            recovery.KernelWorker(ticket, self.store, self.lock.fileno(), popen=popen)
        self.assertEqual(len(calls), 1)
        self.assertEqual((self.store.path.stat().st_mode & 0o777), 0o600)

    def test_child_rechecks_nonce_generation_deadline_and_intent_before_one_write(self):
        ticket = self.ticket()
        self.store.arm(ticket)
        self.enabled = False
        with self.assertRaises(recovery.IntentOff):
            recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER, 1, ticket.nonce, self.store)
        self.enabled = True
        with self.assertRaises(boot.BootFailure):
            recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER, 1, "f" * 32, self.store)
        self.now = ticket.deadline_ns + 1
        with self.assertRaises(boot.BootFailure):
            recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER, 1, ticket.nonce, self.store)
        self.assertEqual(self.control.read_bytes(), b"")
        self.now = ticket.created_ns + 1
        with patch.object(kernel_control.os, "write", wraps=os.write) as writes:
            recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER, 1, ticket.nonce, self.store)
        self.assertEqual(writes.call_count, 1)
        self.assertEqual(self.control.read_bytes(), b"v1 recover 1\n")

    def test_cancellation_is_not_a_join_receipt(self):
        ticket = self.ticket()
        class Child:
            pid = 42
            def poll(self):
                return None
        worker = recovery.KernelWorker(ticket, self.store, self.lock.fileno(),
                                       popen=lambda *_a, **_k: Child())
        self.now = ticket.deadline_ns + 1
        with patch.object(recovery.os, "killpg") as kill:
            worker.cancel_expired()
            worker.cancel_expired()
            self.assertEqual(kill.call_count, 1)
        self.assertFalse(worker.joined)
        self.assertEqual(recovery.classify(ticket, ticket.before, joined=worker.joined), recovery.Resolution.WAIT)

    def test_unsafe_journal_modes_duplicates_and_symlinks_are_rejected(self):
        self.store.arm(self.ticket())
        self.store.path.chmod(0o666)
        with self.assertRaises(boot.BootFailure):
            self.store.read()
        self.store.path.chmod(0o600)
        self.store.path.write_text('{"version":1,"version":1}')
        with self.assertRaises(boot.BootFailure):
            self.store.read()
        self.store.path.unlink()
        self.store.path.symlink_to(self.control)
        with self.assertRaises(OSError):
            self.store.read()

    def test_invalid_metadata_cannot_replace_the_authoritative_action(self):
        self.store.arm(self.ticket())
        before = self.store.path.read_bytes()
        for phase, details in (("", {}), (True, {}), ("observing", [])):
            with self.subTest(phase=phase), self.assertRaises(boot.BootFailure):
                self.store.save(phase, None, details)
            self.assertEqual(self.store.path.read_bytes(), before)

    def test_unknown_dispatch_cannot_be_erased_or_finished_by_cancellation(self):
        ticket = self.ticket()
        self.store.arm(ticket)
        before = self.store.path.read_bytes()
        with self.assertRaisesRegex(boot.BootFailure, "Unresolved"):
            self.store.save("serving", None, {})
        self.assertEqual(self.store.finish(ticket, joined=False), recovery.Resolution.WAIT)
        self.assertEqual(self.store.path.read_bytes(), before)
        self.retired()
        self.assertEqual(self.store.finish(ticket, joined=True), recovery.Resolution.APPLIED)
        self.assertEqual(self.store.read()["phase"], "kernel-applied")
        self.assertEqual(self.store.read()["ticket"], ticket.record())

    def test_isolated_child_prefix_rejects_invalid_arguments_before_state_access(self):
        for arguments in (("--operational-action-child",),
                          ("--operational-action-child", "0", "recover", "1"),
                          ("--operational-action-child", "0", "recover", "01", "a" * 32),
                          ("--operational-action-child", "0", "restart", "1", "a" * 32)):
            result = subprocess.run([sys.executable, "-I", "-B", boot.__file__, *arguments],
                                    capture_output=True, text=True, timeout=5)
            with self.subTest(arguments=arguments):
                self.assertEqual(result.returncode, 1)
                self.assertIn("Invalid action child arguments", result.stderr)
                self.assertNotIn("Traceback", result.stderr)

    def test_inherited_lifetime_lock_survives_parent_description_closure(self):
        ticket = self.ticket()
        ready_read, ready_write = os.pipe()
        own_fd = self.lock.fileno()
        def popen(_argv, **kwargs):
            kwargs["pass_fds"] = (*kwargs["pass_fds"], ready_write)
            return subprocess.Popen([sys.executable, "-I", "-c",
                "import os,sys,time;os.fstat(int(sys.argv[1]));os.write(int(sys.argv[2]),b'1');time.sleep(5)",
                str(own_fd), str(ready_write)], **kwargs)
        worker = recovery.KernelWorker(ticket, self.store, own_fd, popen=popen)
        os.close(ready_write)
        try:
            self.assertTrue(select.select([ready_read], [], [], 3)[0])
            self.assertEqual(os.read(ready_read, 1), b"1")
            self.lock.close()
            with (self.state / "owner.lock").open("a") as replacement:
                with self.assertRaises(BlockingIOError):
                    fcntl.flock(replacement, fcntl.LOCK_EX | fcntl.LOCK_NB)
                self.now = ticket.deadline_ns + 1
                worker.cancel_expired()
                worker.process.wait(timeout=3)
                self.assertTrue(worker.joined)
                fcntl.flock(replacement, fcntl.LOCK_EX | fcntl.LOCK_NB)
        finally:
            os.close(ready_read)
            if worker.process.poll() is None:
                worker.process.kill()
                worker.process.wait(timeout=3)

    def test_lost_write_reply_is_typed_and_reconciled_without_another_write(self):
        ticket = self.ticket()
        self.store.arm(ticket)
        def lost(_path, _action, _generation):
            self.retired()
            raise kernel_control.ActionReplyLost("Incomplete kernel reply")
        with patch.object(recovery, "write_action", side_effect=lost) as writes:
            with self.assertRaisesRegex(boot.BootFailure, "reply"):
                recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER,
                                       1, ticket.nonce, self.store)
            self.assertEqual(writes.call_count, 1)
        self.assertEqual(self.store.read()["phase"], "kernel-dispatch")
        self.assertEqual(self.store.finish(ticket, joined=True), recovery.Resolution.APPLIED)

    def test_changed_boot_cannot_finalize_an_old_action_receipt(self):
        ticket = self.ticket()
        self.store.arm(ticket)
        self.retired()
        self.boot_id.write_text("22222222-2222-2222-2222-222222222222\n")
        with self.assertRaisesRegex(boot.BootFailure, "owner"):
            self.store.finish(ticket, joined=True)
        self.assertEqual(self.store.read()["phase"], "kernel-dispatch")

    def test_future_dated_admission_cannot_execute_early(self):
        ticket = self.ticket()
        ticket = replace(ticket, created_ns=ticket.created_ns + 1,
                         deadline_ns=ticket.deadline_ns + 1)
        self.store.arm(ticket)
        with self.assertRaisesRegex(boot.BootFailure, "deadline"):
            recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER,
                                   1, ticket.nonce, self.store)
        self.assertEqual(self.control.read_bytes(), b"")

    def test_intent_query_cannot_push_the_write_past_its_deadline(self):
        ticket = self.ticket()
        self.store.arm(ticket)
        def slow_intent():
            self.now = ticket.deadline_ns + 1
            return True
        with patch.object(boot, "desired_enabled", slow_intent):
            with self.assertRaisesRegex(boot.BootFailure, "deadline"):
                recovery.execute_child(self.lock.fileno(), kernel_control.Action.RECOVER,
                                       1, ticket.nonce, self.store)
        self.assertEqual(self.control.read_bytes(), b"")

    def test_failed_atomic_commit_never_spawns_a_kernel_writer(self):
        ticket = self.ticket()
        with patch.object(recovery.os, "replace", side_effect=OSError("commit failed")), \
             patch.object(recovery.subprocess, "Popen") as spawned:
            with self.assertRaises(OSError):
                recovery.KernelWorker(ticket, self.store, self.lock.fileno())
            spawned.assert_not_called()
        self.assertIsNone(self.store.read())
        self.assertEqual(list(self.state.glob(".operational-*")), [])
        self.assertEqual(self.control.read_bytes(), b"")


if __name__ == "__main__":
    unittest.main()

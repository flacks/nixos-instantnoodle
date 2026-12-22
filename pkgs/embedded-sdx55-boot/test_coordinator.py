"""Actual coordinator journal and interrupted-service ownership boundaries."""

import configparser
from dataclasses import asdict, replace
import os
import json
import unittest
import subprocess
from unittest.mock import patch

import boot
import coordinator
import kernel_control
import provider
import recovery
import services
import test_services as fixture
import test_firmware
from test_runtime import missed_log, module_log
from test_kernel_control import SAMPLES, raw


class CoordinatorTests(unittest.TestCase):
    command = fixture.ServiceTests.command
    read_command = fixture.ServiceTests.read_command

    def setUp(self):
        fixture.ServiceTests.setUp(self)
        self.journal = coordinator.CoordinatorJournal(self.state / "operational.json", owner_uid=os.getuid())

    def initial(self):
        self.status_path.write_bytes(raw(SAMPLES["booting"]))
        return coordinator.Machine(self.journal, self.lock.fileno())

    def test_off_cold_start_persists_owner_without_consuming_kernel_action(self):
        self.enabled = False
        machine = self.initial()
        machine.advance()
        flow = coordinator.Flow.from_record(self.journal.read()["details"]["flow"])
        self.assertEqual(flow.phase, "off")
        self.assertEqual(flow.generation, 1)
        self.assertFalse(any("StartUnit" in c for c in self.commands))
        self.assertEqual(kernel_control.parse_status(self.status_path.read_bytes()).start_generation, 0)

    def test_pending_service_is_retained_when_a_real_kernel_fault_preempts_it(self):
        machine = self.initial()
        flow = replace(machine.flow(), phase="services")
        machine.save(flow)
        self.status_path.write_bytes(raw(self.ready))
        self.unit = services.unit("oneplus8-ims.service", 1, flow.nonce)
        service_ticket = services.admit(self.unit, "start", 1)
        services.dispatch(service_ticket, self.journal, self.lock.fileno())
        old = self.journal.read()
        self.status_path.write_bytes(raw(dict(self.ready, requested=True, blocked=True,
                                              transport_ready=False)))
        ticket = recovery.prepare_action(kernel_control.Action.RECOVER, 1)
        target = replace(flow, phase="drain", old_generation=1, old_nonce=flow.nonce,
                         generation=2, nonce="b" * 32)
        self.journal.action_flow = target
        self.journal.arm(ticket)
        state = self.journal.read()
        self.assertEqual(state["phase"], "kernel-dispatch")
        self.assertEqual(state["details"]["interrupted"][0]["service_action"],
                         old["details"]["service_action"])
        self.assertEqual(state["details"]["interrupted"][0]["service_job"], 12)
        self.assertEqual(state["ticket"], ticket.record())

    def test_unrelated_kernel_action_cannot_discard_pending_service(self):
        machine = self.initial()
        flow = replace(machine.flow(), phase="services")
        machine.save(flow)
        self.status_path.write_bytes(raw(self.ready))
        self.unit = services.unit("oneplus8-ims.service", 1, flow.nonce)
        service_ticket = services.admit(self.unit, "start", 1)
        services.dispatch(service_ticket, self.journal, self.lock.fileno())
        before = self.journal.path.read_bytes()
        self.status_path.write_bytes(raw(SAMPLES["booting"]))
        start = recovery.prepare_action(kernel_control.Action.START, 1)
        self.journal.action_flow = replace(flow, phase="transfer")
        with self.assertRaises(boot.BootFailure):
            self.journal.arm(start)
        self.assertEqual(self.journal.path.read_bytes(), before)


# Capture the real read boundary before the service fixture stubs it.
read_observation = boot.read_command


EARLY = """Service Version Instance Node Port
15 1 0 2 15 Test service
66 1 165 3 2
15 1 0 3 7
21 1 0 3 9
24 1 100 3 12
22 1 32 3 14
23 1 100 3 15
36 1 0 3 16
49 1 2 3 17
17 1 0 3 21
34 1 0 3 22"""
COMPLETE = EARLY + """
1 1 0 3 63 Wireless Data Service
2 1 0 3 72 Device Management Service
3 1 0 3 57 Network Access Service"""


class LifecycleTests(unittest.TestCase):
    """Peers replace only the kernel effect, loader exec and manager bus."""

    def setUp(self):
        fixture.ServiceTests.setUp(self)
        self.journal = coordinator.CoordinatorJournal(self.state / "operational.json", owner_uid=os.getuid())
        self.registry, self.jobs, self.commands, self.actions = {}, {}, [], []
        self.counter, self.loader_results, self.line_ready = 20, [], True
        self.control = self.pci / "operational_recovery_control"
        self.control.touch()
        self.status_path.write_bytes(raw(SAMPLES["booting"]))
        self.base = dict(self.service)
        self.directory = COMPLETE
        self.dms = (0, "[qrtr://3] Operating mode retrieved:\n\tMode: 'shutting-down'")
        self.machine = self.new_machine()

    def new_machine(self):
        return coordinator.Machine(self.journal, self.lock.fileno(),
            worker_factory=self.kernel_worker,
            qualify=lambda flow: {"generation": flow.generation, "line": True} if self.line_ready else None)

    def service_for(self, unit):
        return self.registry.setdefault(unit, dict(self.base))

    def read_command(self, argv):
        self.commands.append(list(argv))
        if argv == ["qrtr-lookup"]:
            return self.directory
        if argv[0] == "systemctl":
            return "\n".join(k + "=" + v for k, v in self.service_for(argv[2]).items())
        if argv[0] == "journalctl":
            return self.log
        if argv[-3:] == ["NameHasOwner", "s", "org.freedesktop.ModemManager1"]:
            present = any(services._unit(name)[0] == "ModemManager.service"
                          and state["MainPID"] != "0" for name, state in self.registry.items())
            return json.dumps({"type": "b", "data": [present]})
        if argv[-3] in ("GetNameOwner", "GetConnectionUnixProcessID"):
            owners = [state for name, state in self.registry.items()
                      if services._unit(name)[0] == "ModemManager.service"
                      and state["MainPID"] != "0"]
            self.assertEqual(len(owners), 1)
            pid = int(owners[0]["MainPID"])
            owner = f":1.{pid}"
            if argv[-3] == "GetNameOwner":
                self.assertEqual(argv[-2:], ["s", "org.freedesktop.ModemManager1"])
                return json.dumps({"type": "s", "data": [owner]})
            self.assertEqual(argv[-2:], ["s", owner])
            return json.dumps({"type": "u", "data": [pid]})
        self.assertEqual(argv[-2:], ["org.freedesktop.systemd1.Unit", "Job"])
        label = argv[-3].rsplit("/", 1)[1]
        names = [name for name in self.registry if "".join(
            chr(c) if chr(c).isalnum() else f"_{c:02x}" for c in name.encode()) == label]
        self.assertEqual(len(names), 1)
        job = self.jobs.get(names[0], 0)
        return json.dumps({"type": "(uo)", "data": [job, services._job_path(job) if job else "/"]})

    def command(self, argv, timeout, capture=False, pass_fds=(), quiet_stderr=False):
        self.commands.append(list(argv))
        if argv[0] == "qmicli":
            self.assertTrue(capture and quiet_stderr)
            return self.dms
        if "--operational-transfer-child" in argv:
            result = self.loader_results.pop(0) if self.loader_results else 0
            if result == 0:
                status = dict(json.loads(self.status_path.read_bytes()), phase="transport-ready", transport_ready=True)
                self.status_path.write_bytes(raw(status))
                test_firmware.FirmwareTests.mission_children(self)
            return result, None
        action, _, unit, mode = argv[-4:]
        self.assertIn(action, ("StartUnit", "StopUnit"))
        self.assertEqual(mode, "fail" if action == "StartUnit" else "replace")
        before = self.journal.read()
        self.assertEqual(before["phase"], "service-dispatch")
        self.counter += 1
        job = self.counter
        state = self.service_for(unit)
        self.now_us += 1000
        if action == "StartUnit":
            state.update(InvocationID=f"{job:032x}", MainPID="0", ControlPID=str(os.getpid()),
                ActiveState="activating", SubState="condition", Result="success",
                ExecMainPID="0", ExecMainCode="0", ExecMainStatus="0",
                ExecMainStartTimestampMonotonic="0", ControlGroup="/system.slice/" + unit)
            self.jobs[unit] = job
        else:
            # Stopping an already failed instance can leave its failure visible.
            if state["ActiveState"] != "failed":
                state.update(MainPID="0", ControlPID="0", ActiveState="inactive", SubState="dead")
            self.jobs[unit] = 0
        return 0, json.dumps({"type": "o", "data": [services._job_path(job)]})

    def settle(self):
        for unit, job in list(self.jobs.items()):
            if not job:
                continue
            state = self.service_for(unit)
            with patch.dict(os.environ, INVOCATION_ID=state["InvocationID"]):
                try:
                    services.gate(unit, self.journal)
                except boot.BootFailure:
                    state.update(ControlPID="0", ActiveState="inactive", SubState="dead")
                    self.jobs[unit] = 0
                    continue
            role = services._unit(unit)[0]
            pid = 1000 + job
            finite = role in ("embedded-sdx55-runtime.service", "embedded-sdx55-online.service",
                "embedded-sdx55-location-restore.service", "oneplus8-voice-prepare.service",
                "oneplus8-voice-pcm.service")
            state.update(MainPID="0" if finite else str(pid), ControlPID="0",
                ExecMainPID=str(pid), ActiveState="active", SubState="exited" if finite else "running",
                ExecMainCode="1" if finite else "0", ExecMainStatus="0",
                ExecMainStartTimestampMonotonic=str(self.now_us))
            self.jobs[unit] = 0
            if role == "oneplus8-ims.service":
                services.IMS_STATE.mkdir(mode=0o700, exist_ok=True)
                (services.IMS_STATE / "unclean").touch(mode=0o600)

    def kernel_worker(self, ticket, journal, lock_fd):
        journal.arm(ticket)
        recovery.execute_child(lock_fd, ticket.action, ticket.expected_generation, ticket.nonce, journal)
        self.actions.append((ticket.action.value, ticket.expected_generation))
        current = json.loads(self.status_path.read_bytes())
        if ticket.action is kernel_control.Action.START:
            current.update(phase="starting", generation=ticket.expected_generation,
                context_generation=ticket.expected_generation, start_generation=ticket.expected_generation,
                power_up_generation=ticket.expected_generation, start_attempted=True, start_result=0,
                blocked=False, requested=False, irqs_enabled=True, transport_ready=False)
        else:
            g = ticket.expected_generation
            current.update(phase="old-retired", generation=g + 1, context_generation=g,
                source_generation=g, retired_generation=g, joined_generation=g, handoff_generation=g + 1,
                result=0, reset_attempted=True, effect_consumed=True, dma_fenced=True, old_retired=True,
                retirement_verified=True, blocked=True, requested=False, irqs_enabled=False,
                transport_ready=False)
        self.status_path.write_bytes(raw(current))
        class Joined:
            joined = True
            def cancel_expired(self): return False
        return Joined()

    def run_to(self, predicate, limit=150):
        for _ in range(limit):
            self.settle()
            self.machine.advance()
            if predicate():
                return
        self.fail("Coordinator did not reach the expected real boundary: " + self.machine.flow().phase)

    def test_cold_start_reaches_ready_through_real_journal_gate_loader_and_provider(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])
        calls = [c for c in self.commands if "StartUnit" in c]
        self.assertEqual(len(calls), len(coordinator.START_ORDER))
        self.assertTrue(all("@g1-" in c[-2] for c in calls))

    def discovery(self):
        self.run_to(lambda: self.machine.flow().phase == "discovery")
        ipcr = self.controller / (self.controller.name + "_IPCR")
        ipcr.mkdir(exist_ok=True)
        self.refresh = ipcr / "rediscover"
        self.refresh.touch()
        return self.machine.flow()

    def test_missing_directory_refreshes_once_then_qualifies_after_nine_minutes(self):
        flow = self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(self.journal.read()["details"]["discovery"]["ports"], 10)
        self.machine = self.new_machine()
        self.now_us += 5_000_000
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"1\n")
        self.refresh.write_bytes(b"used")
        self.machine = self.new_machine()
        for _ in range(18):
            self.now_us += 30_000_000
            self.machine.advance()
        self.assertEqual(self.machine.flow(), flow)
        self.assertEqual(coordinator._poll_ms(self.machine), 30_000)
        self.assertEqual(self.refresh.read_bytes(), b"used")
        self.assertFalse(any(c[0] == "qmicli" for c in self.commands))
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)
        self.assertEqual(sum("--operational-transfer-child" in c for c in self.commands), 1)
        record = self.journal.read()["details"]["discovery"]
        self.assertEqual((record["refresh"], record["ports"]), ("submitted", 13))

    def test_complete_directory_allocation_failure_does_not_authorize_refresh(self):
        self.discovery()
        self.dms = (1, "")
        for _ in range(9):
            self.machine.advance()
            self.now_us += 2_000_000
        self.now_us += 113_000_000
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "discovery")
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)
        self.assertEqual(self.actions, [("start", 1)])
        self.dms = (0, "Mode: 'online'\nMode: 'offline'")
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "discovery")
        self.dms = (0, "Mode: 'offline'")
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertTrue(all(c == ["qmicli", "-d", "qrtr://3", "--dms-get-operating-mode"]
                            for c in self.commands if c[0] == "qmicli"))
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)

    def test_off_blocks_refresh_then_preserves_low_power_bootstrap(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 10_000_000
        self.enabled = False
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = EARLY + "\n2 1 0 3 72"
        self.run_to(lambda: self.machine.flow().phase == "off")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 4)
        self.assertEqual(self.actions, [("start", 1)])

    def test_unknown_or_partial_directory_never_requests_refresh(self):
        self.discovery()
        for output in ("", EARLY + "\ninvalid", EARLY.replace(" 2 15", " 9 15"),
                       EARLY + "\n2 1 0 3 72", EARLY + "\n2 1 0 3 7",
                       EARLY.replace(" 3 21", " 4 21"), COMPLETE + "\n2 1 0 3 73"):
            self.directory = output
            for _ in range(2):
                self.machine.advance()
                self.now_us += 6_000_000
            self.assertEqual(self.machine.flow().phase, "discovery")
            self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)

    def test_ambiguous_refresh_is_consumed_before_the_write(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 10_000_000
        def interrupted(*args):
            self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "armed")
            raise SystemExit
        with patch.object(coordinator.discovery, "request", side_effect=interrupted):
            with self.assertRaises(SystemExit):
                self.machine.advance()
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])

    def test_refresh_rechecks_ownership_and_cellular_intent(self):
        flow = self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 7_000_000
        with patch.object(boot, "desired_enabled", side_effect=[True, False]):
            self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.service_for(flow.unit(provider.UNIT))["InvocationID"] = "a" * 32
        self.directory = COMPLETE
        self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)

    def test_discovery_rechecks_missing_cellular_intent_without_losing_owners(self):
        flow = self.discovery()
        owners = self.journal.read()["details"]["owners"]
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(boot, "desired_enabled", side_effect=[True, OSError("State unavailable")]):
            self.main_step()
        self.assertEqual(self.machine.flow(), flow)
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "unused")

        # Even with the services back, no radio start until the policy agrees.
        self.directory = COMPLETE
        with patch.object(boot, "desired_enabled", side_effect=[True, boot.BootFailure("WWAN unknown")]):
            self.main_step()
        self.assertEqual(self.machine.flow(), flow)
        self.assertEqual(self.journal.read()["details"]["owners"], owners)
        self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)
        self.assertEqual(self.actions, [("start", 1)])

    def test_incomplete_networkmanager_state_during_discovery(self):
        flow = self.discovery()
        for reads in ([configparser.NoSectionError("main")],
                      [True, configparser.NoOptionError("WWANEnabled", "main")]):
            with patch.object(boot, "desired_enabled", side_effect=reads):
                self.main_step()
            self.assertEqual(self.machine.flow(), flow)
            self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)

    def test_unjoined_cellular_query_stops_discovery(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(boot, "desired_enabled", side_effect=boot.UnjoinedChildError()):
            self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)

    def test_discovery_deadline_closes_refresh_but_keeps_observing(self):
        flow = self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us = flow.deadline_ns // 1000 + 1
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")

    def test_changed_directory_or_off_after_arming_avoids_any_write(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(boot, "desired_enabled", side_effect=[True, True, False]):
            self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "armed")
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")

    def test_missing_intent_after_arming_keeps_refresh_consumed(self):
        flow = self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(boot, "desired_enabled", side_effect=[True, True, ValueError("WWAN unknown")]):
            self.main_step()
        self.assertEqual(self.machine.flow(), flow)
        self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "armed")
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)
        self.assertEqual(self.actions, [("start", 1)])

    def test_directory_completes_during_final_probe(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(coordinator.discovery, "observe", side_effect=[
                coordinator.discovery.parse(EARLY), coordinator.discovery.parse(COMPLETE)]):
            self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 10)

    def test_unavailable_interface_or_short_write_cannot_rearm(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        with patch.object(coordinator.discovery, "request", side_effect=OSError()) as request:
            self.machine.advance()
            self.machine = self.new_machine()
            self.machine.advance()
            self.assertEqual(request.call_count, 1)
        self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "unknown")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")

    def test_discovery_lost_reads_are_observations_only(self):
        self.discovery()
        with patch.object(boot, "read_command", side_effect=boot.ObservationTimeout()):
            self.machine.advance()
        with patch.object(boot, "command", side_effect=subprocess.TimeoutExpired("qmicli", 10)):
            self.machine.advance()
        self.dms = (0, "Mode: 'unknown'")
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "discovery")
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 2)
        with patch.object(boot, "read_command", side_effect=boot.UnjoinedChildError()):
            with self.assertRaises(boot.UnjoinedChildError):
                self.machine.advance()

    def test_hardware_request_preempts_stalled_discovery(self):
        self.discovery()
        self.directory = EARLY
        self.machine.advance()
        self.now_us += 6_000_000
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.advance()
        self.assertEqual(self.refresh.read_bytes(), b"")
        self.directory = COMPLETE
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2)])
        self.assertEqual(self.journal.read()["details"]["discovery"]["refresh"], "unused")

    def test_ambiguous_online_failure_never_replays_radio_command(self):
        unit = self.machine.flow().unit("embedded-sdx55-online.service")
        self.run_to(lambda: self.jobs.get(unit))
        self.settle()
        self.service_for(unit).update(ActiveState="failed", SubState="failed",
                                     Result="exit-code", ExecMainStatus="1")
        self.machine.advance()
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 3)
        self.assertEqual(self.actions, [("start", 1)])

    def test_efs_activation_between_service_samples_does_not_delay_firmware(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        state = self.journal.read()
        unit = state["details"]["service_action"]["unit"]
        before = provider._service(unit)
        self.settle()
        after = provider._service(unit)
        with patch.object(provider, "_service", side_effect=[before, after]):
            self.machine.advance()
        self.assertEqual(self.journal.read(), state)
        self.assertLessEqual(coordinator._poll_ms(self.machine), 500)
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().index, 1)
        self.assertLessEqual(coordinator._poll_ms(self.machine), 500)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c for c in self.commands), len(coordinator.START_ORDER))
        self.assertEqual(self.actions, [("start", 1)])

    def test_admitted_efs_observation_error_does_not_select_idle_wait(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        self.settle()
        self.machine.unavailable("Observation failed")
        self.machine = self.new_machine()
        self.assertLessEqual(coordinator._poll_ms(self.machine), 500)
        start = self.now_us
        self.now_us = self.journal.read()["details"]["service_action"]["deadline_us"] + 1
        self.assertEqual(coordinator._poll_ms(self.machine), 30_000)
        self.now_us = start + 500_000
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(coordinator._poll_ms(self.machine), 30_000)
        self.assertEqual(self.actions, [("start", 1)])

    def test_voice_runtime_observation_failure_recovers_the_same_start(self):
        voice = "oneplus8-voice-runtime.service"
        index = coordinator.START_ORDER.index(voice)
        self.run_to(lambda: self.machine.flow().index == index
                    and self.journal.read()["phase"] == "service-dispatch")
        state = self.journal.read()["details"]
        unit = self.machine.flow().unit(voice)
        self.assertEqual(state["service_action"]["unit"], unit)
        self.assertTrue(state["service_call_joined"])
        self.assertIsNotNone(state["service_job"])

        # systemd finished the start, but its job could not be observed.
        self.settle()
        with patch.object(services, "_job", side_effect=boot.BootFailure("Bus unavailable")):
            self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertEqual(self.journal.read()["details"]["service_job"], state["service_job"])
        self.assertEqual(self.service_for(unit)["ActiveState"], "active")
        self.assertEqual(self.jobs[unit], 0)
        self.machine = self.new_machine()
        self.assertEqual(coordinator._poll_ms(self.machine), 500)
        self.machine.advance()
        self.assertEqual(self.machine.flow().index, index + 1)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        owners = self.journal.read()["details"]["owners"]
        self.assertEqual(owners[voice]["invocation"], self.service_for(unit)["InvocationID"])
        self.assertEqual([c[-2] for c in self.commands if "StartUnit" in c],
                         [self.machine.flow().unit(role) for role in coordinator.START_ORDER])
        self.assertEqual(self.actions, [("start", 1)])

    def voice_start_after_read_error(self):
        unit = self.machine.flow().unit("oneplus8-voice-runtime.service")
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch"
                    and self.journal.read()["details"]["service_action"]["unit"] == unit)
        # The job was submitted. Losing a status read before ExecCondition
        # runs revokes admission, so the condition skips this invocation.
        with patch.object(services, "_job", side_effect=OSError("Read interrupted")):
            with self.assertRaises(OSError):
                self.machine.advance()
        self.machine.unavailable("Read interrupted")
        self.settle()
        self.assertEqual(self.service_for(unit)["ActiveState"], "inactive")
        self.assertEqual(self.jobs[unit], 0)
        return unit

    def test_joined_voice_rejection_after_read_error_retries_only_voice(self):
        unit = self.voice_start_after_read_error()
        before = self.machine.flow()
        self.machine.advance()
        self.assertEqual(self.machine.flow(), replace(before, phase="services", attempts=1))
        self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        starts = [cmd[-2] for cmd in self.commands if "StartUnit" in cmd]
        expected = [before.unit(role) for role in coordinator.START_ORDER]
        expected.insert(before.index, unit)
        self.assertEqual(starts, expected)
        self.assertEqual(self.actions, [("start", 1)])

    def test_repeated_read_timeouts_before_voice_retry_keep_the_same_budget(self):
        unit = self.voice_start_after_read_error()
        self.machine.advance()
        before = self.machine.flow()
        self.assertEqual((before.phase, before.attempts), ("services", 1))
        for i in range(10):
            with patch.object(boot, "read_command", read_observation), \
                    patch.object(boot, "command", side_effect=subprocess.TimeoutExpired("systemctl", 5)):
                self.main_step()
            self.assertIsNone(self.last_error)
            self.assertEqual(self.machine.flow(), before)
            self.assertIsNone(self.journal.read()["details"].get("ready"))
            self.now_us += 5_000_000
        self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        starts = [cmd[-2] for cmd in self.commands if "StartUnit" in cmd]
        expected = [before.unit(role) for role in coordinator.START_ORDER]
        expected.insert(before.index, unit)
        self.assertEqual(starts, expected)
        self.assertEqual(self.actions, [("start", 1)])

    def test_unreadable_policy_before_each_service_start_keeps_prior_owners(self):
        for index, role in enumerate(coordinator.START_ORDER):
            self.run_to(lambda: self.machine.flow().phase == "services"
                        and self.machine.flow().index == index
                        and self.journal.read()["phase"] == "coordinator")
            before = self.machine.flow()
            owners = self.journal.read()["details"]["owners"]
            for error in (OSError(), configparser.NoSectionError("main"),
                          ValueError(), boot.BootFailure("WWAN unknown"), None):
                with self.subTest(role=role, error=type(error).__name__), \
                        patch.object(boot, "desired_enabled", side_effect=[True, error]):
                    self.main_step()
                    self.assertEqual(self.machine.flow(), before)
                    self.assertEqual(self.journal.read()["phase"], "coordinator")
                    self.assertEqual(self.journal.read()["details"]["owners"], owners)
                    self.assertEqual(sum("StartUnit" in c for c in self.commands), index)
            self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual([c[-2] for c in self.commands if "StartUnit" in c],
                         [self.machine.flow().unit(role) for role in coordinator.START_ORDER])
        self.assertEqual(self.actions, [("start", 1)])

    def test_off_at_voice_admission_rechecks_policy_before_reenable(self):
        unit = self.voice_start_after_read_error()
        self.machine.advance()
        before = self.machine.flow()
        with patch.object(boot, "desired_enabled", side_effect=[True, False]):
            self.main_step()
        self.assertEqual(self.machine.flow(), before)
        self.enabled = False
        self.main_step()
        self.assertEqual(self.machine.flow().phase, "off")
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)
        self.enabled = True
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 2)

    def test_unjoined_policy_query_cannot_retry_service_admission(self):
        unit = self.voice_start_after_read_error()
        self.machine.advance()
        with patch.object(boot, "desired_enabled", side_effect=[True, boot.UnjoinedChildError()]):
            self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.machine = self.new_machine()
        self.main_step()
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)

    def test_wwan_timeout_at_voice_admission_rechecks_intent_before_start(self):
        unit = self.voice_start_after_read_error()
        self.machine.advance()
        before = self.machine.flow()
        with patch.object(boot, "desired_enabled", side_effect=[True, boot.ObservationTimeout()]):
            self.machine.advance()
        self.assertEqual(self.machine.flow(), before)
        self.enabled = False
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "off")
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)

    def test_timeout_after_dispatch_is_armed_does_not_grant_another_start(self):
        unit = self.voice_start_after_read_error()
        self.machine.advance()
        # The third check is after the durable service-dispatch record.
        with patch.object(boot, "desired_enabled", side_effect=[True, True, boot.ObservationTimeout()]):
            self.main_step()
        self.assertEqual(self.journal.read()["phase"], "service-dispatch")
        self.assertFalse(self.journal.read()["details"]["service_call_joined"])
        self.machine = self.new_machine()
        self.main_step()
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)

    def test_unjoined_read_during_voice_admission_is_not_retryable(self):
        self.voice_start_after_read_error()
        self.machine.advance()
        with patch.object(boot, "read_command", side_effect=boot.UnjoinedChildError("Not joined")):
            self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")

    def test_joined_voice_rejection_preserves_retry_limit_after_restart(self):
        for attempt in range(3):
            unit = self.voice_start_after_read_error()
            self.assertEqual(self.machine.flow().attempts, attempt)
            state = self.journal.read()["details"]
            ticket = services.ServiceTicket.from_record(state["service_action"])
            with self.assertRaises(services.ServiceRejected):
                services.finish(ticket, self.journal)
            self.machine = self.new_machine()
            self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertIn("budget exhausted", self.journal.read()["details"]["unavailable_reason"])
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 3)
        self.assertEqual(self.actions, [("start", 1)])

    def test_joined_voice_rejection_respects_cellular_off(self):
        unit = self.voice_start_after_read_error()
        self.enabled = False
        self.machine.advance()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "off")
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)
        self.enabled = True
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 2)
        self.assertEqual(self.actions, [("start", 1)])

    def test_joined_voice_rejection_keeps_original_deadline(self):
        unit = self.voice_start_after_read_error()
        self.now_us = self.machine.flow().deadline_ns // 1000 + 1
        self.machine.advance()
        self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertIn("deadline", self.last_error)
        self.assertEqual(sum("StartUnit" in c and c[-2] == unit for c in self.commands), 1)

    def test_replayed_voice_rejection_requires_matching_joined_job(self):
        self.voice_start_after_read_error()
        ticket = services.ServiceTicket.from_record(self.journal.read()["details"]["service_action"])
        with self.assertRaises(services.ServiceRejected):
            services.finish(ticket, self.journal)
        state = self.journal.read()
        details = state["details"]
        for field, value in (
            ("service_job", None), ("service_call_joined", False),
            ("service_failure", None),
            ("service_failure", dict(details["service_failure"], invocation=None)),
            ("service_failure", dict(details["service_failure"], generation=True)),
            ("service_failure", dict(details["service_failure"], generation=2)),
            ("service_failure", dict(details["service_failure"], unit="other.service")),
            ("flow", dict(details["flow"], index=7)),
            ("flow", dict(details["flow"], generation=2)),
        ):
            with self.subTest(field=field, value=value):
                invalid = dict(state, details=dict(details, **{field: value}))
                self.journal._write(invalid)
                with self.assertRaisesRegex(boot.BootFailure, "Rejected start"):
                    self.machine.advance()
                self.assertEqual(self.journal.read(), invalid)

    def test_rejected_firmware_service_after_observation_error_is_not_retried(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        self.machine.unavailable("Observation failed")
        self.settle()
        self.machine.advance()
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertIn("Firmware provider", self.journal.read()["details"]["unavailable_reason"])
        self.assertEqual(sum("StartUnit" in c for c in self.commands), 1)
        self.assertEqual(self.actions, [("start", 1)])

    def missed_window(self):
        self.run_to(lambda: self.machine.flow().phase == "ack")
        self.now_us += 130_000_000
        self.log = missed_log()

    def test_missed_module_recovers_then_requalifies_on_same_boot(self):
        self.missed_window()
        self.enabled = False
        self.now_us += 100_000_000
        self.machine.advance()
        self.assertEqual(self.actions, [("start", 1)])
        self.assertEqual(self.machine.flow().phase, "ack")
        self.enabled = True
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.journal.read()["ticket"]["reason"], "runtime-missed")
        self.log = module_log()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2)])
        details = self.journal.read()["details"]
        self.assertEqual(details["ready"]["generation"], 2)
        self.assertIsNone(details["missed_module"])
        self.assertEqual(self.machine.flow().recoveries, 0)

    def test_missed_module_then_debug_mode_replaces_failed_efs_and_requalifies(self):
        self.missed_window()
        first = self.machine.flow()
        self.machine.advance()
        self.assertEqual(self.journal.read()["ticket"]["reason"], "runtime-missed")

        # On the handset, EFS got EIO as the first transport was retired.
        efs = self.service_for(first.unit("embedded-sdx55-efs-service.service"))
        efs.update(MainPID="0", ActiveState="failed", SubState="failed",
                   Result="exit-code", ExecMainCode="1", ExecMainStatus="1")
        self.loader_results = [boot.DEBUG_MODE, 0]
        self.log = module_log()
        self.line_ready = False
        self.run_to(lambda: self.machine.flow().generation == 3)
        self.assertEqual(self.journal.read()["ticket"]["reason"], "loader-debug")
        self.run_to(lambda: self.machine.flow().phase == "waiting")
        self.assertEqual(self.machine.flow().recoveries, 2)
        self.assertIsNone(self.journal.read()["details"]["ready"])
        self.line_ready = True
        self.run_to(lambda: self.machine.flow().phase == "ready")

        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2),
                                        ("recover", 2), ("start", 3)])
        self.assertEqual(efs["ActiveState"], "failed")
        current = self.machine.flow()
        self.assertEqual(current.boot_id, first.boot_id)
        self.assertEqual(current.recoveries, 0)
        details = self.journal.read()["details"]
        self.assertEqual(details["runtime_receipt"]["owner"]["attempt"]["generation"], 3)
        self.assertEqual(details["runtime_receipt"]["acknowledged_bytes"], 603100)
        self.assertEqual({role: owner["unit"] for role, owner in details["owners"].items()},
                         {role: current.unit(role) for role in coordinator.START_ORDER})
        self.assertEqual([cmd[-2] for cmd in self.commands if "StartUnit" in cmd],
                         [first.unit(role) for role in coordinator.START_ORDER[:2]]
                         + [current.unit(role) for role in coordinator.START_ORDER])

    def test_missed_module_budget_is_not_renewed_by_restart(self):
        for generation in (1, 2, 3):
            self.run_to(lambda: self.machine.flow().phase == "ack")
            self.assertEqual(self.machine.flow().generation, generation)
            start = self.now_us // 1000 + 1
            self.now_us += 130_000_000
            self.log = missed_log().replace("=11000 ", f"={start} ").replace(
                "=131073", f"={start + 120_073}")
            self.machine = self.new_machine()
            self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2),
                                        ("recover", 2), ("start", 3)])
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(len(self.actions), 5)

    def test_missed_module_pre_effect_refusal_rechecks_failure(self):
        self.missed_window()
        self.machine.worker_factory = self.known_no_effect_worker
        self.machine.advance()
        self.machine = self.new_machine()
        self.machine.advance()
        self.log = module_log()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1), ("recover-not-applied", 1),
                                        ("recover", 1), ("start", 2)])

    def test_missed_module_quiesced_without_reset_keeps_kernel_failure(self):
        self.missed_window()
        self.machine.worker_factory = self.known_no_effect_worker
        self.machine.advance()
        ticket = self.journal.read()["ticket"]
        # A refused PCIe reset can restore the phase label while the actual
        # MHI transport remains blocked with its interrupts disabled.
        status = dict(ticket["before"], source_generation=1, result=-22,
                      abort_result=-61, blocked=True, irqs_enabled=False,
                      transport_ready=False, pm_refs=3)
        self.status_path.write_bytes(raw(status))
        self.machine = self.new_machine()
        with patch.object(provider, "observe", side_effect=AssertionError(
                "A blocked transport cannot revalidate a runtime provider")):
            self.machine.advance()
        state = self.journal.read()
        self.assertEqual(state["phase"], "kernel-unavailable")
        self.assertEqual(state["ticket"], ticket)
        self.assertEqual(state["details"]["kernel_failure"], status)
        self.assertEqual(state["details"]["flow"]["phase"], "unavailable")
        self.assertIn("result=-22", state["details"]["unavailable_reason"])
        self.assertEqual(len(state["details"]["owners"]), 2)
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.journal.read(), state)
        self.assertEqual(self.actions, [("start", 1), ("recover-not-applied", 1)])

    def test_restart_after_kernel_refusal_cannot_drain_or_retry(self):
        self.missed_window()
        self.machine.worker_factory = self.known_no_effect_worker
        self.machine.advance()
        record = self.journal.read()
        ticket = recovery.ActionTicket.from_record(record["ticket"])
        rejected = dict(record["ticket"]["before"], source_generation=1,
                        result=-22, abort_result=-61, blocked=True, irqs_enabled=False,
                        transport_ready=False, pm_refs=3)
        self.status_path.write_bytes(raw(rejected))
        self.assertEqual(self.journal.finish(ticket, joined=False), recovery.Resolution.WAIT)
        self.assertEqual(self.journal.read(), record)
        self.assertEqual(self.journal.finish(ticket, joined=True), recovery.Resolution.UNAVAILABLE)
        # Simulate exiting after finish() but before the coordinator updates
        # its flow. Even a subsequent status change must not revive this ticket.
        self.status_path.write_bytes(raw(dict(rejected, requested=True, result=-16)))
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        state = self.journal.read()
        self.assertEqual(state["phase"], "kernel-unavailable")
        self.assertEqual(state["details"]["kernel_failure"], rejected)
        self.assertEqual(state["details"]["owners"], record["details"]["owners"])
        self.assertIn("result=-22", self.machine.notice)
        self.assertEqual(self.actions, [("start", 1), ("recover-not-applied", 1)])

    def test_one_failed_ack_observation_retries_same_runtime(self):
        self.run_to(lambda: self.machine.flow().phase == "ack")
        with patch.object(provider, "observe", side_effect=OSError()):
            self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "ack")
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])

    def test_missing_log_and_partial_module_never_admit_recovery(self):
        self.missed_window()
        self.now_us += 100_000_000
        for self.log in ("", module_log().replace("acked_bytes=52 ", "acked_bytes=51 ")):
            with self.assertRaisesRegex(boot.BootFailure, "ACK deadline"):
                self.machine.advance()
        self.assertEqual(self.actions, [("start", 1)])

    def test_missed_module_revalidated_by_worker_before_writing(self):
        self.missed_window()
        def change_log(ticket, journal, lock_fd):
            self.log = module_log()
            return self.kernel_worker(ticket, journal, lock_fd)
        self.machine.worker_factory = change_log
        before = self.control.read_bytes()
        with self.assertRaisesRegex(boot.BootFailure, "terminal runtime"):
            self.machine.advance()
        self.assertEqual(self.control.read_bytes(), before)
        self.assertEqual(self.actions, [("start", 1)])

    def test_never_started_service_gets_one_immediate_stop_check(self):
        self.loader_results = [boot.DEBUG_MODE, 0]
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        state = self.journal.read()
        ticket = services.ServiceTicket.from_record(state["details"]["service_action"])
        self.assertEqual(ticket.action, "stop")
        self.assertEqual(ticket.attempt.previous_invocation, "")
        self.assertEqual(coordinator._poll_ms(self.machine), 0)

        # A queued job still blocks cleanup, even for an unused unit.
        self.jobs[ticket.unit] = state["details"]["service_job"]
        self.machine.advance()
        self.assertEqual(self.journal.read(), state)
        self.assertEqual(coordinator._poll_ms(self.machine), 1000)
        self.machine = self.new_machine()
        self.assertEqual(coordinator._poll_ms(self.machine), 1000)
        self.jobs[ticket.unit] = 0
        self.machine.advance()
        self.assertEqual(self.machine.flow().index, 1)
        self.assertEqual(coordinator._poll_ms(self.machine), 0)
        self.assertEqual(sum("StopUnit" in c for c in self.commands), 1)

    def test_recovery_advances_promptly_after_each_confirmed_stop(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.loader_results = [boot.DEBUG_MODE, 0]
        for generation in (1, 2):
            for index, role in enumerate(services.STOP_ORDER):
                self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
                state = self.journal.read()["details"]
                ticket = services.ServiceTicket.from_record(state["service_action"])
                self.assertEqual(ticket.action, "stop")
                self.assertEqual(services._unit(ticket.unit)[0], role)
                self.assertIn(f"@g{generation}-", ticket.unit)
                # All first-generation services ran. None ran on the debug boot.
                self.assertEqual(coordinator._poll_ms(self.machine), 1000 if generation == 1 else 0)
                if index == 0:
                    # Even a joined StopUnit method may have an outstanding job.
                    self.jobs[ticket.unit] = state["service_job"]
                    self.machine.advance()
                    self.assertEqual(self.machine.flow().index, 0)
                    self.assertEqual(coordinator._poll_ms(self.machine), 1000)
                    self.jobs[ticket.unit] = 0
                self.machine.advance()
                self.assertEqual(self.machine.flow().index, index + 1)
                self.assertEqual(coordinator._poll_ms(self.machine), 0)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(coordinator._poll_ms(self.machine), 30_000)
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2),
                                        ("recover", 2), ("start", 3)])
        self.assertEqual(sum("StopUnit" in c for c in self.commands), 2 * len(services.STOP_ORDER))

    def test_confirmed_stop_resumes_cleanup_after_transient_observation_failure(self):
        self.loader_results = [boot.DEBUG_MODE, 0]
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        job = self.journal.read()["details"]["service_job"]
        deadline = self.machine.flow().deadline_ns
        with patch.object(services, "_job", side_effect=boot.BootFailure("Bus unavailable")):
            self.main_step()
        self.assertEqual(self.machine.flow().phase, "unavailable")
        self.assertEqual(self.journal.read()["details"]["service_job"], job)
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().index, 1)
        self.assertEqual(self.machine.flow().phase, "drain")
        self.assertEqual(self.machine.flow().deadline_ns, deadline)
        self.assertEqual(coordinator._poll_ms(self.machine), 0)
        self.enabled = None
        self.machine.advance()
        self.assertEqual(coordinator._poll_ms(self.machine), 1000)
        self.assertEqual(self.machine.flow().index, 1)
        self.enabled = True
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StopUnit" in c for c in self.commands), len(services.STOP_ORDER))
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2)])

    def test_debug_startup_recovers_once_and_uses_fresh_service_names(self):
        self.loader_results = [boot.DEBUG_MODE, 0]
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2)])
        self.assertEqual(self.machine.flow().generation, 2)
        self.assertEqual(self.boot_id.read_text().strip(), self.machine.flow().boot_id)

    def test_hardware_fault_during_manager_start_retains_and_drains_old_job(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch"
            and services._unit(self.journal.read()["details"]["service_action"]["unit"])[0]
            == "ModemManager.service")
        old = self.machine.flow()
        status = dict(json.loads(self.status_path.read_bytes()), requested=True, blocked=True,
                      transport_ready=False)
        self.status_path.write_bytes(raw(status))
        self.machine.advance()  # No gesture or service completion before preemption.
        self.assertEqual(len(self.journal.read()["details"]["interrupted"]), 1)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2)])
        self.assertNotEqual(self.machine.flow().nonce, old.nonce)

    def test_restart_after_kernel_effect_does_not_replay_start(self):
        self.machine.advance()
        self.assertEqual(self.journal.read()["phase"], "kernel-dispatch")
        self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])

    def test_restart_after_service_receipt_does_not_start_it_twice(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        self.settle()
        ticket = services.ServiceTicket.from_record(self.journal.read()["details"]["service_action"])
        services.finish(ticket, self.journal)
        self.machine = self.new_machine()
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(sum("StartUnit" in c and c[-2] == ticket.unit for c in self.commands), 1)

    def test_line_or_apn_failure_waits_without_resetting_healthy_hardware(self):
        self.line_ready = False
        self.run_to(lambda: self.machine.flow().phase == "waiting")
        for _ in range(5): self.machine.advance()
        self.assertEqual(self.actions, [("start", 1)])

    def test_waiting_and_ready_coordinator_reentry_preserves_all_existing_owners(self):
        self.line_ready = False
        self.run_to(lambda: self.machine.flow().phase == "waiting")
        before = self.journal.read()["details"]
        actions = list(self.actions)
        effects = [c for c in self.commands if any(x in c for x in
                   ("StartUnit", "StopUnit", "--operational-transfer-child"))]
        for line_ready in (False, True, True):
            self.line_ready = line_ready
            # Reopen the durable journal, as a new process does after the old
            # owner releases its lifetime lock. No process-local state is reused.
            self.journal = coordinator.CoordinatorJournal(self.journal.path, owner_uid=os.getuid())
            self.machine = self.new_machine()
            self.machine.advance()
            after = self.journal.read()["details"]
            self.assertEqual(self.machine.flow().phase, "ready" if line_ready else "waiting")
            self.assertEqual(after["owners"], before["owners"])
            self.assertEqual(after["flow"]["nonce"], before["flow"]["nonce"])
            self.assertEqual(after["flow"]["generation"], before["flow"]["generation"])
            self.assertEqual(self.actions, actions)
            self.assertEqual([c for c in self.commands if any(x in c for x in
                ("StartUnit", "StopUnit", "--operational-transfer-child"))], effects)

    def test_resume_owner_read_error_requalifies_without_restarting_services(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        before = self.journal.read()["details"]
        self.commands.clear()
        with patch.object(services, "_job", side_effect=boot.BootFailure("Bus unavailable")):
            self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "waiting")
        self.assertIsNone(self.journal.read()["details"]["ready"])
        self.machine = self.new_machine()
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "ready")
        self.assertEqual(self.journal.read()["details"]["owners"], before["owners"])
        self.assertFalse(any("StartUnit" in c or "StopUnit" in c for c in self.commands))
        self.assertEqual(self.actions, [("start", 1)])

    def test_read_timeouts_do_not_replay_owners(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        owners = self.journal.read()["details"]["owners"]
        self.commands.clear()
        for executable in ("systemctl", "busctl"):
            def read(argv):
                if argv[0] == executable:
                    return read_observation(argv)
                return self.read_command(argv)

            with self.subTest(executable=executable), patch.object(boot, "read_command", read), \
                    patch.object(boot, "command", side_effect=subprocess.TimeoutExpired(executable, 5)) as run:
                self.machine.advance()
                self.assertEqual(self.machine.flow().phase, "waiting")
                self.assertIsNone(self.journal.read()["details"]["ready"])
                self.assertEqual(run.call_count, 1)
            self.machine.advance()
            self.assertEqual(self.machine.flow().phase, "ready")
            self.assertEqual(self.journal.read()["details"]["owners"], owners)
        self.assertFalse(any("StartUnit" in c or "StopUnit" in c for c in self.commands))
        self.assertEqual(self.actions, [("start", 1)])

    def test_wwan_query_timeout_withdraws_readiness_without_restarting(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        owners = self.journal.read()["details"]["owners"]
        argv = ["nmcli", "-t", "-f", "WWAN", "radio"]
        self.commands.clear()
        with patch.object(boot, "desired_enabled", lambda: read_observation(argv)), \
                patch.object(boot, "command", side_effect=subprocess.TimeoutExpired(argv, 5)):
            self.machine.advance()
            self.assertEqual(self.machine.flow().phase, "waiting")
            self.assertIsNone(self.journal.read()["details"]["ready"])
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "ready")
        self.assertEqual(self.journal.read()["details"]["owners"], owners)
        self.assertFalse(any("StartUnit" in c or "StopUnit" in c for c in self.commands))
        self.assertEqual(self.actions, [("start", 1)])

    def test_wwan_query_timeout_defers_start(self):
        argv = ["nmcli", "-t", "-f", "WWAN", "radio"]
        before = self.machine.flow()
        with patch.object(boot, "desired_enabled", lambda: read_observation(argv)), \
                patch.object(boot, "command", side_effect=subprocess.TimeoutExpired(argv, 5)) as run:
            self.machine.advance()
            run.assert_called_once_with(argv, 5, capture=True)
        self.assertEqual(self.machine.flow(), before)
        self.assertFalse(self.actions)
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])

    def test_transient_readiness_bus_loss_remains_observable_and_recovers(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        def unavailable(_flow):
            raise boot.BootFailure("Transient bus owner loss")
        self.machine.qualify = unavailable
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "waiting")
        self.machine.qualify = lambda flow: {"generation": flow.generation}
        self.machine.advance()
        self.assertEqual(self.machine.flow().phase, "ready")
        self.assertEqual(self.actions, [("start", 1)])

    def test_off_after_consumed_start_finishes_bootstrap_then_resumes_without_reload(self):
        self.machine.advance()
        self.enabled = False
        self.run_to(lambda: self.machine.flow().phase == "off")
        started = [services._unit(c[-2])[0] for c in self.commands if "StartUnit" in c]
        self.assertEqual(tuple(started), coordinator.START_ORDER[:4])
        self.enabled = True
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start", 1)])
        self.assertEqual(sum("--operational-transfer-child" in c for c in self.commands), 1)

    def test_unserved_hardware_recovery_is_bounded(self):
        self.loader_results = [boot.DEBUG_MODE] * 3
        with self.assertRaisesRegex(boot.BootFailure, "Unserved hardware recovery budget"):
            self.run_to(lambda: False)
        self.assertEqual(self.actions, [("start", 1), ("recover", 1), ("start", 2),
                                        ("recover", 2), ("start", 3)])

    def test_expired_cold_start_cannot_create_a_new_kernel_effect(self):
        self.now_us = self.machine.flow().deadline_ns // 1000 + 1
        with self.assertRaisesRegex(boot.BootFailure, "phase deadline"):
            self.machine.advance()
        self.assertEqual(self.actions, [])
        self.assertEqual(self.control.read_bytes(), b"")

    def test_expired_service_step_cannot_create_a_fresh_manager_job(self):
        self.run_to(lambda: self.machine.flow().phase == "services" and self.machine.flow().index == 4)
        starts = sum("StartUnit" in c for c in self.commands)
        self.now_us = self.machine.flow().deadline_ns // 1000 + 1
        with self.assertRaisesRegex(boot.BootFailure, "phase deadline"):
            self.machine.advance()
        self.assertEqual(sum("StartUnit" in c for c in self.commands), starts)

    def test_new_service_ticket_cannot_outlive_the_current_step_budget(self):
        self.run_to(lambda: self.machine.flow().phase == "services" and self.machine.flow().index == 4)
        deadline = self.now_us * 1000 + 5_500_000_000
        self.machine.save(replace(self.machine.flow(), deadline_ns=deadline))
        self.machine.advance()
        record = self.journal.read()["details"]["service_action"]
        self.assertLessEqual(record["deadline_us"] * 1000, deadline)

    def test_timely_service_receipt_can_be_observed_after_step_deadline(self):
        self.run_to(lambda: self.journal.read()["phase"] == "service-dispatch")
        self.settle()
        old = self.machine.flow()
        self.now_us = old.deadline_ns // 1000 + 1
        self.machine.advance()
        self.assertEqual(self.machine.flow().index, old.index + 1)
        self.assertGreater(self.machine.flow().deadline_ns, self.now_us * 1000)

    def known_no_effect_worker(self, ticket, journal, lock_fd):
        # Exercise the real durable admission/dispatch and file write. The
        # fixture kernel leaves status unchanged: finish must prove NOT_APPLIED.
        journal.arm(ticket)
        recovery.execute_child(lock_fd, ticket.action, ticket.expected_generation,
                               ticket.nonce, journal)
        self.actions.append((ticket.action.value + "-not-applied", ticket.expected_generation))

        class Joined:
            joined = True

            def cancel_expired(self):
                return False

        return Joined()

    def main_step(self):
        self.settle()
        try:
            self.last_error = None
            self.machine.advance()
        except (boot.BootFailure, OSError, ValueError) as error:
            self.last_error = str(error)
            # Same policy as coordinator.main, with no change to the exception
            # or transition implementation under test.
            self.machine.unavailable("Modem transition unavailable; ownership retained")

    def check_reenabled(self, intent, *, long_pause=False, reopen=False):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        original_owners = self.journal.read()["details"]["owners"]
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.worker_factory = self.known_no_effect_worker
        self.main_step()
        self.assertEqual(self.journal.read()["phase"], "kernel-dispatch")
        self.assertEqual(self.actions, [("start", 1), ("recover-not-applied", 1)])

        self.machine.worker_factory = self.kernel_worker
        self.enabled = intent
        self.main_step()  # Reconcile the joined, definitively unapplied ticket.
        if intent is not True:
            self.assertEqual(len(self.actions), 2)  # No new effect while Off/unknown.
            self.assertEqual(self.journal.read()["details"]["owners"], original_owners)
            self.assertEqual(kernel_control.parse_status(self.status_path.read_bytes()).generation, 1)

        if long_pause:
            self.now_us = self.machine.flow().deadline_ns // 1000 + 700_000_000
        if reopen:
            self.journal = coordinator.CoordinatorJournal(self.journal.path, owner_uid=os.getuid())
            self.machine = self.new_machine()
        self.enabled = True
        self.machine.worker_factory = self.kernel_worker
        for _ in range(100):
            self.main_step()
            if self.machine.flow().phase == "ready" or self.last_error == "Invalid recovery target generation":
                break
        self.assertEqual(self.machine.flow().phase, "ready",
                         "An intentional Off or transient unknown intent stranded recovery")
        self.assertEqual(self.machine.flow().generation, 2)
        self.assertEqual(self.actions, [("start", 1), ("recover-not-applied", 1),
                                        ("recover", 1), ("start", 2)])

    def test_intent_off_then_on_after_proven_no_effect(self):
        self.check_reenabled(False)

    def test_unknown_intent_then_on_after_proven_no_effect(self):
        self.check_reenabled(None)

    def test_always_enabled_known_no_effect_retry_is_a_working_control(self):
        self.check_reenabled(True)


    def test_long_off_retains_retry_budget_and_resumes_with_fresh_deadline(self):
        self.check_reenabled(False, long_pause=True)

    def test_off_wait_survives_coordinator_reentry(self):
        self.check_reenabled(False, long_pause=True, reopen=True)

    def test_unknown_wait_survives_coordinator_reentry(self):
        self.check_reenabled(None, reopen=True)

    def test_last_moment_intent_change_does_not_discard_known_no_effect(self):
        for intent in (False, None):
            with self.subTest(intent=intent):
                self.run_to(lambda: self.machine.flow().phase == "ready")
                fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                             blocked=True, transport_ready=False)
                self.status_path.write_bytes(raw(fault))
                self.machine.worker_factory = self.known_no_effect_worker
                self.main_step()
                before = len(self.actions)
                self.machine.worker_factory = self.kernel_worker
                original = recovery.prepare_action
                def changed(*args, **kwargs):
                    self.enabled = intent
                    return original(*args, **kwargs)
                with patch.object(recovery, "prepare_action", side_effect=changed):
                    self.main_step()
                self.assertEqual(len(self.actions), before)
                self.assertEqual(self.journal.read()["phase"], "kernel-not-applied")
                self.enabled = True
                self.run_to(lambda: self.machine.flow().phase == "ready")

    def test_unjoined_worker_cannot_gain_retry_permission_from_intent_changes(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.worker_factory = self.known_no_effect_worker
        self.main_step()
        worker = self.machine.worker
        worker.joined = False
        before = list(self.actions)
        for intent in (False, True, None, True):
            self.enabled = intent
            self.main_step()
            self.assertIs(self.machine.worker, worker)
            self.assertEqual(self.journal.read()["phase"], "kernel-dispatch")
            self.assertEqual(self.actions, before)
        worker.joined = True
        self.machine.worker_factory = self.kernel_worker
        self.run_to(lambda: self.machine.flow().phase == "ready")

    def test_ambiguous_effect_cannot_be_normalized_into_a_retry(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.worker_factory = self.known_no_effect_worker
        self.main_step()
        unknown = dict(fault, phase="unavailable", generation=2, source_generation=1,
                       result=-5, effect_consumed=True, reset_attempted=True)
        self.status_path.write_bytes(raw(unknown))
        before = list(self.actions)
        for intent in (False, True, None, True):
            self.enabled = intent
            self.main_step()
            self.assertEqual(self.actions, before)
        self.assertEqual(self.journal.read()["phase"], "kernel-unavailable")

    def test_intent_pauses_do_not_refill_the_pre_effect_retry_count(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.worker_factory = self.known_no_effect_worker
        for index in range(30):
            self.enabled = index % 3 != 1
            self.main_step()
        retries = [x for x in self.actions if x[0] == "recover-not-applied"]
        self.assertEqual(len(retries), 4)  # Initial admission plus three bounded retries.
        self.assertEqual(self.machine.flow().attempts, 3)
        self.assertEqual(kernel_control.parse_status(self.status_path.read_bytes()).generation, 1)

    def check_unapplied_start_after_intent(self, intent):
        self.machine.worker_factory = self.known_no_effect_worker
        self.main_step()
        self.assertEqual(self.actions, [("start-not-applied", 1)])
        self.machine.worker_factory = self.kernel_worker
        self.enabled = intent
        self.main_step()
        self.assertEqual(self.journal.read()["phase"], "kernel-not-applied")
        self.assertEqual(self.actions, [("start-not-applied", 1)])
        self.now_us = self.machine.flow().deadline_ns // 1000 + 700_000_000
        self.enabled = True
        self.run_to(lambda: self.machine.flow().phase == "ready")
        self.assertEqual(self.actions, [("start-not-applied", 1), ("start", 1)])

    def test_unapplied_start_can_wait_for_long_intent_off(self):
        self.check_unapplied_start_after_intent(False)

    def test_unapplied_start_can_wait_for_unknown_intent(self):
        self.check_unapplied_start_after_intent(None)

    def test_unreadable_intent_after_unapplied_recovery_keeps_its_ticket(self):
        self.run_to(lambda: self.machine.flow().phase == "ready")
        fault = dict(json.loads(self.status_path.read_bytes()), requested=True,
                     blocked=True, transport_ready=False)
        self.status_path.write_bytes(raw(fault))
        self.machine.worker_factory = self.known_no_effect_worker
        self.main_step()
        before = list(self.actions)
        self.machine.worker_factory = self.kernel_worker
        with patch.object(boot, "desired_enabled", side_effect=OSError("Settings unavailable")):
            self.main_step()
        self.assertEqual(self.journal.read()["phase"], "kernel-not-applied")
        self.assertEqual(self.actions, before)
        self.run_to(lambda: self.machine.flow().phase == "ready")



if __name__ == "__main__":
    unittest.main()

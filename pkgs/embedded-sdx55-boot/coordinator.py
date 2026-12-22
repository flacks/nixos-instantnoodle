"""One durable owner for operational modem generations and their services.

Kernel retirement, current firmware and usable line readiness remain separate
boundaries. A stopped/failed service never authorizes a hardware reset.
"""

import configparser
from contextlib import contextmanager
from dataclasses import asdict, dataclass, fields, replace
import fcntl
import json
import os
from pathlib import Path
import re
import secrets
import signal
import socket
import time

import boot
import discovery
import firmware
import provider
import recovery
import services
from kernel_control import Action, RuntimeStatus, StatusFile, U64_MAX


START_ORDER = (
    "embedded-sdx55-efs-service.service", "embedded-sdx55-runtime.service",
    "embedded-sdx55-online.service", "embedded-sdx55-location-restore.service",
    "ModemManager.service", "oneplus8-ims.service", "oneplus8-voice-prepare.service",
    "oneplus8-voice-pcm.service", "oneplus8-voice-runtime.service", "oneplus8-voice-route.service",
)
PHASES = frozenset(("start", "transfer", "services", "ack", "discovery", "drain", "qualify",
                    "ready", "off", "waiting", "unavailable"))


@dataclass(frozen=True)
class Flow:
    version: int
    boot_id: str
    kernel: str
    controller: str
    generation: int
    nonce: str
    old_generation: int
    old_nonce: str
    phase: str
    index: int
    deadline_ns: int
    recoveries: int
    attempts: int

    def __post_init__(self):
        boot.require(type(self.version) is int and self.version == 1
                     and self.phase in PHASES and provider._counter(self.generation),
                     "Invalid coordinator generation or phase")
        provider.ProviderAttempt(self.boot_id, self.kernel, self.controller,
                                  self.generation, "", 1)
        boot.require(type(self.nonce) is str and bool(re.fullmatch(r"[0-9a-f]{32}", self.nonce))
                     and type(self.old_generation) is int
                     and (self.old_generation == 0 and self.old_nonce == "" or
                          self.old_generation == self.generation - 1
                          and bool(re.fullmatch(r"[0-9a-f]{32}", self.old_nonce))),
                     "Invalid coordinator service namespace")
        boot.require(type(self.index) is int and 0 <= self.index <= len(START_ORDER)
                     and provider._counter(self.deadline_ns)
                     and type(self.recoveries) is int and 0 <= self.recoveries <= 2
                     and type(self.attempts) is int and 0 <= self.attempts <= 3,
                     "Invalid coordinator budget")

    @classmethod
    def from_record(cls, value):
        boot.require(type(value) is dict and set(value) == {f.name for f in fields(cls)},
                     "Invalid coordinator journal schema")
        try:
            return cls(**value)
        except (TypeError, ValueError) as error:
            raise boot.BootFailure("Malformed coordinator flow") from error

    def unit(self, role, *, old=False):
        return services.unit(role, self.old_generation if old else self.generation,
                             self.old_nonce if old else self.nonce)


class CoordinatorJournal(services.ServiceJournal):
    """Retain interrupted service ownership while the kernel fences hardware."""

    action_flow = None

    @staticmethod
    def _validate(value):
        services.ServiceJournal._validate(value)
        if "flow" in value["details"]:
            Flow.from_record(value["details"]["flow"])
        boot.require("kernel_retry_waiting" not in value["details"]
                     or value["details"]["kernel_retry_waiting"] is True,
                     "Invalid kernel retry intent wait")
        interrupted = value["details"].get("interrupted", [])
        boot.require(type(interrupted) is list and len(interrupted) <= 2,
                     "Invalid interrupted service ownership")
        for record in interrupted:
            boot.require(type(record) is dict and set(record) == {
                "service_action", "service_job", "service_call_joined"}
                and type(record["service_call_joined"]) is bool,
                "Invalid interrupted service record")
            services.ServiceTicket.from_record(record["service_action"])
            job = record["service_job"]
            boot.require(job is None or provider._counter(job, (1 << 32) - 1),
                         "Invalid interrupted job")

    def arm(self, ticket):
        current = self.read()
        boot.require(current is not None and current["phase"] != "kernel-dispatch"
                     and type(self.action_flow) is Flow, "Missing coordinator action transition")
        old = Flow.from_record(current["details"]["flow"])
        target = self.action_flow
        boot.require((target.boot_id, target.kernel, target.controller) == (
            ticket.boot_id, ticket.kernel, ticket.controller), "Coordinator action owner changed")
        details = dict(current["details"], flow=asdict(target))
        details.pop("kernel_retry_waiting", None)
        details.pop("kernel_failure", None)
        if current["phase"] == "service-dispatch":
            service = services.ServiceTicket.from_record(details["service_action"])
            boot.require(ticket.action is Action.RECOVER
                and service.attempt.generation == ticket.expected_generation == old.generation
                and services._unit(service.unit)[1] == (old.generation, old.nonce),
                "Only a current hardware recovery can preempt this service")
            interrupted = list(details.get("interrupted", []))
            interrupted.append({name: details[name] for name in (
                "service_action", "service_job", "service_call_joined")})
            details["interrupted"] = interrupted
        if ticket.action is Action.RECOVER:
            boot.require(target.phase == "drain"
                and target.old_generation == ticket.expected_generation
                and target.generation == ticket.expected_generation + 1,
                "Invalid recovery target generation")
        else:
            boot.require(target.phase == "transfer" and target.generation == ticket.expected_generation,
                         "Invalid startup target generation")
        self._write(dict(version=1, phase="kernel-dispatch", ticket=ticket.record(), details=details))
        self.action_flow = None


def _notify(text):
    address = os.environ.get("NOTIFY_SOCKET")
    if address:
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as channel:
            channel.connect("\0" + address[1:] if address.startswith("@") else address)
            channel.sendall(text.encode())


def _cellular_intent():
    """An unreadable policy grants no authority to start the radio."""
    try:
        enabled = boot.desired_enabled()
    except boot.UnjoinedChildError:
        raise
    except (boot.BootFailure, configparser.Error, OSError, ValueError):
        return None
    return enabled if type(enabled) is bool else None


def _budget(flow, limit=180):
    seconds = (flow.deadline_ns - time.monotonic_ns()) // 1_000_000_000
    boot.require(seconds >= 1, "Coordinator phase deadline expired before a new effect")
    return min(limit, seconds)


class Machine:
    def __init__(self, journal, lock_fd, *, worker_factory=recovery.KernelWorker, qualify=None):
        firmware._lock(lock_fd)
        self.journal, self.lock_fd = journal, lock_fd
        self.worker_factory, self.worker, self.qualify = worker_factory, None, qualify
        self.poll_drain_now = False
        self.notice = "Initializing modem owner"
        identity = recovery._identity()
        record = journal.read()
        if record is None:
            status = recovery._status()
            # There is no silent adoption of an unjournaled operational stack.
            boot.require(status.generation == status.context_generation == 1
                         and status.start_generation == 0 and status.phase == "booting",
                         "Operational startup already has another or unknown owner")
            flow = Flow(1, *identity, 1, secrets.token_hex(16), 0, "", "start", 0,
                        time.monotonic_ns() + 180_000_000_000, 0, 0)
            journal.save("coordinator", None, {"flow": asdict(flow), "owners": {}, "interrupted": []})
        flow = self.flow()
        boot.require(identity == (flow.boot_id, flow.kernel, flow.controller),
                     "Coordinator boot, kernel or controller changed")

    def flow(self):
        return Flow.from_record(self.journal.read()["details"]["flow"])

    def save(self, flow, **updates):
        state = self.journal.read()
        details = dict(state["details"], **updates, flow=asdict(flow))
        if state["phase"] in ("kernel-dispatch", "service-dispatch", "kernel-unavailable"):
            # Observation/cancellation never erases an unresolved effect owner.
            self.journal._write(dict(state, details=details))
        else:
            if state["ticket"] is not None:
                details["last_kernel"] = state["ticket"]
            self.journal.save("coordinator", None, details)

    def changed(self, flow, phase, *, seconds=180, **updates):
        return replace(flow, phase=phase, deadline_ns=time.monotonic_ns() + seconds * 1_000_000_000,
                       **updates)

    def unavailable(self, reason):
        flow = self.flow()
        self.save(replace(flow, phase="unavailable"), unavailable_reason=reason, ready=None)
        self.notice = reason

    def launch(self, ticket, target):
        self.journal.action_flow = target
        self.worker = self.worker_factory(ticket, self.journal, self.lock_fd)

    def recover(self, status, *, failure=None):
        flow = self.flow()
        if flow.old_generation == status.context_generation and flow.generation == status.context_generation + 1:
            boot.require(flow.attempts < 3, "Kernel pre-effect refusal budget exhausted")
            target = replace(flow, attempts=flow.attempts + 1)
        else:
            boot.require(flow.recoveries < 2, "Unserved hardware recovery budget exhausted")
            target = self.changed(flow, "drain", seconds=600,
                old_generation=status.context_generation, old_nonce=flow.nonce,
                generation=status.context_generation + 1, nonce=secrets.token_hex(16),
                index=0, attempts=0, recoveries=flow.recoveries + 1)
        ticket = recovery.prepare_action(Action.RECOVER, status.context_generation, failure=failure,
                                         timeout=_budget(target, 120))
        ticket = replace(ticket, deadline_ns=min(ticket.deadline_ns, target.deadline_ns))
        self.launch(ticket, target)
        self.notice = "Fencing the failed modem generation"

    def _kernel_result(self):
        state = self.journal.read()
        ticket = recovery.ActionTicket.from_record(state["ticket"])
        joined = self.worker.joined if self.worker is not None else True
        if self.worker is not None:
            self.worker.cancel_expired()
        result = self.journal.finish(ticket, joined=joined)
        if result is recovery.Resolution.WAIT:
            self.notice = "Waiting for the admitted kernel operation to settle"
            return
        self.worker = None
        flow = self.flow()
        if result is recovery.Resolution.APPLIED:
            # The next phase starts when the completed kernel operation is
            # reconciled. Its own action ticket kept the prior absolute limit.
            self.save(self.changed(flow, "transfer") if ticket.action is Action.START else flow)
        elif result is recovery.Resolution.NOT_APPLIED and flow.attempts < 3:
            self._retry_not_applied()
        elif result is recovery.Resolution.REJECTED and recovery._status().requested:
            self.recover(recovery._status())
        else:
            self._kernel_unavailable()

    def _kernel_unavailable(self):
        state = self.journal.read()
        failure = state["details"].get("kernel_failure")
        if failure:
            reason = (f"Modem {state['ticket']['action']} unavailable "
                      f"(generation={failure['generation']}, result={failure['result']}, "
                      f"blocked={failure['blocked']}, reset_attempted={failure['reset_attempted']})")
        else:
            reason = "Kernel ownership is unavailable"
        self.unavailable(reason + ". No reset replay or reboot")

    def _retry_not_applied(self):
        state = self.journal.read()
        boot.require(state["phase"] == "kernel-not-applied",
                     "No joined unapplied kernel action to retry")
        ticket = recovery.ActionTicket.from_record(state["ticket"])
        boot.require(recovery._identity() == (ticket.boot_id, ticket.kernel, ticket.controller)
                     and recovery.classify(ticket, recovery._status(), joined=True)
                         is recovery.Resolution.NOT_APPLIED,
                     "Unapplied kernel action evidence changed")
        flow = self.flow()
        boot.require(flow.attempts < 3, "Kernel pre-effect refusal budget exhausted")

        def wait_for_intent():
            current = self.journal.read()
            boot.require(current["phase"] == "kernel-not-applied"
                         and current["ticket"] == ticket.record(),
                         "Kernel retry owner changed while waiting for intent")
            if "kernel_retry_waiting" not in current["details"]:
                self.journal._write(dict(current, details=dict(
                    current["details"], kernel_retry_waiting=True)))
            self.notice = "Kernel action was not applied; waiting for Cellular intent"

        try:
            recovery._intent()
            if state["details"].get("kernel_retry_waiting") is True:
                # The previous ticket is complete and joined. A recorded intent
                # pause may renew the next action's deadline, never its count.
                flow = self.changed(flow, flow.phase,
                    seconds=600 if ticket.action is Action.RECOVER else 180)
                self.journal._write(dict(state, details=dict(
                    state["details"], flow=asdict(flow))))
            if ticket.action is Action.RECOVER:
                failure = (recovery.missed_window(state["details"], ticket.expected_generation)
                           if ticket.reason == "runtime-missed" else None)
                self.recover(recovery._status(), failure=failure)
            else:
                target = self.changed(flow, "transfer", attempts=flow.attempts + 1)
                retry = recovery.prepare_action(Action.START, flow.generation,
                                                 timeout=_budget(target, 120))
                retry = replace(retry, deadline_ns=min(retry.deadline_ns, target.deadline_ns))
                self.launch(retry, target)
        except (recovery.IntentOff, recovery.IntentUnavailable):
            # Keep the durable joined/no-effect result. Generic unavailable
            # handling would discard its retry phase and strand re-enablement.
            wait_for_intent()

    def _service_result(self):
        state = self.journal.read()
        ticket = services.ServiceTicket.from_record(state["details"]["service_action"])
        try:
            receipt = services.finish(ticket, self.journal)
        except services.ServiceRejected:
            self._rejected_service()
            return
        if receipt is None:
            self.notice = "Waiting for the owned service job and processes"
            return
        self._commit_service(ticket, receipt)

    def _rejected_service(self):
        # A failed status read can mark the flow unavailable before the
        # submitted job finishes. Only its recorded rejection permits retry.
        state = self.journal.read()
        details = state["details"]
        failure = details.get("service_failure")
        boot.require(state["phase"] == "service-rejected" and details["service_call_joined"]
                     and details["service_job"] is not None and type(failure) is dict
                     and provider._counter(failure.get("generation"))
                     and provider._invocation(failure.get("invocation"), empty=True),
                     "Rejected start lacks a completed service job")
        flow = Flow.from_record(details["flow"])
        ticket = services.ServiceTicket.from_record(details["service_action"])
        owner = ticket.attempt
        boot.require(ticket.action == "start" and flow.phase in ("services", "unavailable")
                     and flow.index < len(START_ORDER)
                     and ticket.unit == failure.get("unit") == flow.unit(START_ORDER[flow.index])
                     and owner.generation == failure["generation"] == flow.generation
                     and (owner.boot_id, owner.kernel, owner.controller)
                     == (flow.boot_id, flow.kernel, flow.controller),
                     "Rejected start does not match the current service step")
        role = START_ORDER[flow.index]
        if role in ("embedded-sdx55-runtime.service", "embedded-sdx55-efs-service.service"):
            self.unavailable("Firmware provider failed; its effects will not be replayed")
        elif role == "embedded-sdx55-online.service":
            self.unavailable("Radio mode command outcome unknown; online service will not be replayed")
        elif flow.attempts < 2:
            # Keep the original phase deadline and re-enter normal admission,
            # including the current Cellular intent and old-owner checks.
            self.save(replace(flow, phase="services", attempts=flow.attempts + 1))
        else:
            self.unavailable("Service startup retry budget exhausted")

    def _commit_service(self, ticket, receipt):
        flow = self.flow()
        role = services._unit(ticket.unit)[0]
        expected = (services.STOP_ORDER if ticket.action == "stop" else START_ORDER)[flow.index]
        boot.require(role == expected and receipt.unit == ticket.unit
                     and receipt.generation == ticket.attempt.generation,
                     "Completed service does not match the coordinator step")
        details = self.journal.read()["details"]
        if ticket.action == "stop":
            # A transient observation error can leave the flow unavailable
            # while the same stop is still journaled. Only its verified receipt
            # resumes cleanup, with the original retirement deadline.
            self.save(replace(flow, phase="drain", index=flow.index + 1, attempts=0))
            self.poll_drain_now = True
        else:
            owners = dict(details.get("owners", {}), **{services._unit(ticket.unit)[0]: asdict(receipt)})
            if services._unit(ticket.unit)[0] == "embedded-sdx55-runtime.service":
                self.save(self.changed(flow, "ack", attempts=0), owners=owners)
            else:
                self.save(self.changed(flow, "services", index=flow.index + 1, attempts=0), owners=owners)

    def _owned(self, role, flow):
        receipt = self.journal.read()["details"].get("owners", {}).get(role)
        if receipt is None or receipt.get("unit") != flow.unit(role):
            return False
        current, job = services._observe(receipt["unit"])
        if (current.invocation, current.exec_pid, current.started_us) != (
                receipt["invocation"], receipt["pid"], receipt["started_us"]) or job:
            return False
        try:
            provider._usable(current)
        except boot.BootFailure:
            return False
        return True

    def _discovery(self, flow, details, enabled):
        """Only a cold or freshly recovered provider can request rediscovery."""
        owner = provider.restore_owner(details["provider_owner"])
        receipt = provider.ProviderReceipt(owner, boot.MODULE_SHA256,
                                           sum(size for _, size in boot.MODULE_RANGES))
        boot.require(flow.index == 2 and not flow.attempts
                     and owner.attempt.generation == flow.generation
                     and owner.attempt.unit == flow.unit(provider.UNIT)
                     and details["runtime_receipt"] == asdict(receipt)
                     and set(details["owners"]) == set(START_ORDER[:2])
                     and not details.get("ready"), "Discovery outside initial modem startup")
        provider._same_context(owner.attempt)
        previous = details.get("discovery")
        boot.require(type(previous) is dict
                     and previous.get("refresh") in ("unused", "armed", "submitted", "unknown")
                     and "early_ns" in previous and (previous["early_ns"] is None
                         or provider._counter(previous["early_ns"], time.monotonic_ns())),
                     "Invalid discovery record")
        directory = discovery.observe()
        now = time.monotonic_ns()
        early = directory is not None and directory.partial_startup()
        record = dict(ports=directory.ports if directory else None,
                      required=sorted(directory.services & discovery.REQUIRED) if directory else [],
                      early_ns=(previous["early_ns"] or now) if early else None,
                      refresh=previous["refresh"], readable=False)
        needed = discovery.REQUIRED if enabled else {2}
        complete = directory is not None and needed <= directory.services
        if complete:
            record["readable"] = discovery.mode_readable()
        refresh = (enabled and early and record["refresh"] == "unused"
                   and record["early_ns"] + 5_000_000_000 <= now < flow.deadline_ns)
        if record["readable"] or refresh:
            try:
                boot.require(all(self._owned(role, flow) for role in START_ORDER[:2]),
                             "Firmware owner changed during discovery")
                provider._same_owner(owner, provider._service(owner.attempt.unit))
            except boot.ObservationTimeout:
                self.notice = "Waiting to recheck discovery ownership"
                return
            if _cellular_intent() is not enabled:
                self.notice = "Waiting to recheck Cellular intent"
                return
            provider._same_context(owner.attempt)
            if record["readable"]:
                self.save(self.changed(flow, "services"), discovery=record)
                return
            # This is an advisory, idempotent directory request. Its durable
            # admission is consumed even on a crash, timeout or lost reply.
            firmware._lock(self.lock_fd)
            self.save(flow, discovery=dict(record, refresh="armed"))
            if time.monotonic_ns() >= flow.deadline_ns or discovery.observe() != directory:
                return
            if _cellular_intent() is not True:
                self.notice = "Waiting to recheck Cellular intent"
                return
            provider._same_context(owner.attempt)
            if time.monotonic_ns() >= flow.deadline_ns:
                return
            try:
                submitted = discovery.request(flow)
            except OSError:
                submitted = False
            record["refresh"] = "submitted" if submitted else "unknown"
        if record != previous:
            self.save(flow, discovery=record)
        self.notice = ("Waiting for a readable modem operating mode" if complete else
                       "Waiting for the modem service directory")

    def advance(self):
        self.poll_drain_now = False
        flow = self.flow()
        status = recovery._status()
        state = self.journal.read()
        if state["phase"] == "kernel-dispatch":
            self._kernel_result()
            return
        if state["phase"] == "kernel-not-applied":
            self._retry_not_applied()
            return
        if state["phase"] == "kernel-unavailable":
            # A restart can land between recording the outcome and updating
            # the flow. Preserve the failed ticket in either case.
            if flow.phase != "unavailable":
                self._kernel_unavailable()
            else:
                self.notice = state["details"].get("unavailable_reason", "Modem unavailable")
            return
        enabled = _cellular_intent()
        if (status.requested and status.generation == status.context_generation
                and status.phase in ("booting", "starting", "start-failed", "transport-ready")
                and enabled is True):
            self.recover(status)
            return
        if state["phase"] == "service-dispatch":
            self._service_result()
            return
        if state["phase"] == "service-applied":
            ticket = services.ServiceTicket.from_record(state["details"]["service_action"])
            receipt = services.ServiceReceipt(**state["details"]["service_receipt"])
            self._commit_service(ticket, receipt)
            return
        if state["phase"] == "service-rejected":
            self._rejected_service()
            return
        if enabled is None:
            if flow.phase == "ready":
                self.save(replace(flow, phase="waiting"), ready=None)
            self.notice = "Waiting for authoritative Cellular intent"
            return
        if flow.phase == "unavailable":
            self.notice = "Modem unavailable; ownership and diagnostics retained"
            return
        if flow.phase == "off":
            if not enabled:
                self.notice = "Cellular is intentionally off"
                return
            phase = "start" if status.start_generation == 0 else (
                "drain" if flow.old_generation else
                "services" if flow.index < len(START_ORDER) else "qualify")
            self.save(self.changed(flow, phase, seconds=600 if phase == "drain" else 180))
            return
        if flow.phase == "start":
            if not enabled:
                self.save(replace(flow, phase="off"))
                return
            ticket = recovery.prepare_action(Action.START, flow.generation, timeout=_budget(flow, 120))
            ticket = replace(ticket, deadline_ns=min(ticket.deadline_ns, flow.deadline_ns))
            self.launch(ticket, self.changed(flow, "transfer"))
            return
        if flow.phase == "transfer":
            # Admission is durable before the real loader can see the channel.
            if state["details"].get("transfer_dispatched") == flow.generation:
                receipt = firmware.wait_mission(flow.generation)
            else:
                boot.require(_budget(flow) >= 110,
                             "Coordinator phase deadline cannot cover the bounded firmware worker")
                self.save(flow, transfer_dispatched=flow.generation)
                receipt = firmware.transfer(self.lock_fd, flow.generation)
            if type(receipt) is firmware.TransferFailure:
                self.save(flow, transfer_failure=asdict(receipt))
                current = recovery._status()
                if enabled and (receipt.exit_status == boot.DEBUG_MODE or current.requested):
                    self.recover(current, failure=receipt if receipt.exit_status == boot.DEBUG_MODE else None)
                else:
                    self.unavailable("Firmware startup failed; no blind image replay")
            else:
                self.save(self.changed(flow, "services", index=0), mission=dict(
                    generation=receipt.generation, efs_inode=receipt.efs_inode, ip_inode=receipt.ip_inode))
            return
        if flow.phase == "drain":
            boot.require(recovery._retired(status) and status.generation == flow.generation,
                         "No complete retirement for old-service cleanup")
            if flow.index < len(services.STOP_ORDER):
                role = services.STOP_ORDER[flow.index]
                ticket = services.admit(flow.unit(role, old=True), "stop", flow.generation,
                                        timeout=_budget(flow))
                ticket = replace(ticket, deadline_us=min(ticket.deadline_us, flow.deadline_ns // 1000))
                services.dispatch(ticket, self.journal, self.lock_fd)
                # A loader failure can precede every client. Check a submitted
                # stop for an unused unit once, without assuming it completed.
                self.poll_drain_now = not (ticket.attempt.previous_invocation
                                           or ticket.previous_group or ticket.previous_job)
            else:
                interrupted = self.journal.read()["details"].get("interrupted", [])
                boot.require(all(r["service_call_joined"] for r in interrupted),
                             "An interrupted manager method remains unjoined")
                receipt = services.retire_ims_marker(flow.generation, self.journal, self.lock_fd,
                    units=tuple(flow.unit(role, old=True) for role in services.STOP_ORDER))
                self.save(self.changed(flow, "start", old_generation=0, old_nonce="", index=0),
                          owners={}, interrupted=[], ims_retirement=asdict(receipt),
                          provider_attempt=None, provider_owner=None, runtime_receipt=None,
                          missed_module=None, ready=None)
            return
        if flow.phase == "services":
            if flow.index == len(START_ORDER):
                self.save(self.changed(flow, "qualify"))
                return
            role = START_ORDER[flow.index]
            if not enabled and role not in services.BOOTSTRAP_UNITS:
                self.save(replace(flow, phase="off"))
                return
            # A joined query can be repeated before admission. Never include
            # dispatch here, since it durably arms a potentially ambiguous job.
            try:
                if self._owned(role, flow):
                    self.save(self.changed(flow, "services", index=flow.index + 1))
                    return
                if role == "embedded-sdx55-runtime.service":
                    attempt = provider.admit(flow.generation, unit=flow.unit(role))
                    self.save(flow, provider_attempt=asdict(attempt), provider_owner=None)
                ticket = services.admit(flow.unit(role), "start", flow.generation, timeout=_budget(flow))
            except (boot.ObservationTimeout, recovery.IntentUnavailable) as error:
                if (isinstance(error, recovery.IntentUnavailable)
                        and not isinstance(error.__cause__, boot.ObservationTimeout)):
                    raise
                _budget(flow)
                self.notice = "Waiting to recheck service before starting it"
                return
            ticket = replace(ticket, deadline_us=min(ticket.deadline_us, flow.deadline_ns // 1000))
            services.dispatch(ticket, self.journal, self.lock_fd)
            return
        if flow.phase == "discovery":
            self._discovery(flow, state["details"], enabled)
            return
        if flow.phase == "ack":
            details = state["details"]
            raw = details.get("provider_owner")
            owner = provider.restore_owner(raw) if raw else provider.pin(
                provider.ProviderAttempt(**details["provider_attempt"]))
            if owner is not None:
                if raw is None:
                    self.save(flow, provider_owner=asdict(owner))
                try:
                    receipt = provider.observe(owner)
                except (boot.BootFailure, OSError, ValueError):
                    if time.monotonic_ns() >= flow.deadline_ns:
                        raise
                    self.notice = "Waiting to recheck the pinned runtime provider"
                    return
                if type(receipt) is provider.MissedModule:
                    if not enabled:
                        self.notice = "Runtime module missed; waiting for Cellular intent"
                        return
                    boot.require(flow.index == 1 and owner.attempt.unit == flow.unit(provider.UNIT)
                                 and flow.generation == status.context_generation
                                 and set(details["owners"]) == set(START_ORDER[:2])
                                 and not details.get("runtime_receipt") and not details.get("ready"),
                                 "Missed module outside current startup")
                    if flow.recoveries >= 2:
                        self.unavailable("Runtime module missed; hardware recovery budget exhausted")
                        return
                    self.save(flow, missed_module=asdict(receipt))
                    self.recover(status, failure=receipt)
                    return
                if receipt is not None:
                    self.save(self.changed(flow, "discovery", index=flow.index + 1),
                              runtime_receipt=asdict(receipt),
                              discovery=dict(ports=None, required=[], early_ns=None,
                                             refresh="unused", readable=False))
                    return
            boot.require(time.monotonic_ns() < flow.deadline_ns, "Current runtime module ACK deadline expired")
            self.notice = "Waiting for current-generation runtime firmware ACKs"
            return
        if flow.phase in ("qualify", "waiting", "ready"):
            if not enabled:
                self.save(replace(flow, phase="off"))
                return
            for index, role in enumerate(START_ORDER):
                try:
                    owned = self._owned(role, flow)
                except (boot.BootFailure, OSError, ValueError):
                    # A bus read can fail during resume. Revoke readiness,
                    # retain the receipts and retry the read without effects.
                    if flow.phase != "waiting":
                        self.save(replace(flow, phase="waiting"), ready=None)
                    self.notice = "Waiting to recheck modem service ownership"
                    return
                if not owned:
                    if role in ("embedded-sdx55-runtime.service", "embedded-sdx55-efs-service.service"):
                        self.unavailable("Firmware owner changed without a hardware recovery")
                    else:
                        self.save(self.changed(flow, "services", index=index, attempts=0))
                    return
            try:
                if self.qualify is None:
                    from readiness import observe
                    result = observe(flow)
                else:
                    result = self.qualify(flow)
            except (boot.BootFailure, OSError, ValueError):
                # A disappearing bus name or registration reply revokes
                # readiness, not ownership. Keep observing without replaying
                # firmware or requiring a new hardware fault to retry reads.
                result = None
            if result is not None:
                if flow.phase != "ready":
                    self.save(replace(flow, phase="ready", recoveries=0, attempts=0), ready=result)
                self.notice = "Current modem data, SMS, IMS, voice and location are ready"
            else:
                if flow.phase != "waiting":
                    self.save(replace(flow, phase="waiting"), ready=None)
                self.notice = "Firmware and services are ready; waiting for line or data policy"


def _poll_ms(machine):
    flow = machine.flow()
    if flow.phase == "discovery":
        remaining = flow.deadline_ns - time.monotonic_ns()
        if remaining <= 0:
            return 30_000
        return 1_000 if remaining > 165_000_000_000 else 5_000
    # Cleared on every advance. Only a verified stop allows another dispatch.
    if flow.phase == "drain" and machine.poll_drain_now:
        return 0
    # The modem asks for its module shortly after EFS starts. A failed
    # observation can leave a submitted job in the journal even when the
    # inner phase says unavailable. Reconcile it without resubmitting it.
    if flow.phase in ("services", "unavailable"):
        state = machine.journal.read()
        details = state["details"]
        if (state["phase"] == "service-dispatch" and details["service_call_joined"]
                and details["service_job"] is not None
                and time.monotonic_ns() // 1000 < details["service_action"]["deadline_us"]):
            return 500
        if flow.phase == "services" and flow.index < 2:
            return 250
    return 30_000 if flow.phase in ("ready", "waiting", "off", "unavailable") else 1_000


@contextmanager
def _signal_pipe():
    # A handler that returns leaves poll waiting until its original deadline.
    # Queue the notification even when termination arrives just before poll.
    reader, writer = os.pipe2(os.O_NONBLOCK | os.O_CLOEXEC)
    try:
        previous = signal.set_wakeup_fd(writer)
        try:
            yield reader
        finally:
            signal.set_wakeup_fd(previous)
    finally:
        os.close(writer)
        os.close(reader)


def main():
    boot.require(os.geteuid() == 0, "Operational modem coordinator requires root")
    boot.STATE.mkdir(mode=0o700, parents=True, exist_ok=True)
    descriptor = os.open(boot.STATE / "owner.lock", os.O_RDWR | os.O_CREAT | os.O_CLOEXEC | os.O_NOFOLLOW, 0o600)
    stop = False
    def stopping(_signum, _frame):
        nonlocal stop
        stop = True
    signal.signal(signal.SIGTERM, stopping)
    signal.signal(signal.SIGINT, stopping)
    try:
        fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
        journal = CoordinatorJournal(boot.STATE / "operational.json")
        machine = Machine(journal, descriptor)
        _notify("READY=1\nSTATUS=Modem generation owner initialized")
        with _signal_pipe() as wake_fd, StatusFile(boot.PCI, wake_fd=wake_fd) as events:
            last = None
            while not stop:
                events.read()  # Acknowledge notifications on this retained fd.
                try:
                    machine.advance()
                except (boot.BootFailure, OSError, ValueError) as error:
                    # Preserve where observation failed without logging bus
                    # replies, subscriber information or payloads.
                    if machine.flow().phase != "unavailable":
                        origin = error.__traceback__
                        while origin.tb_next and origin.tb_next.tb_frame.f_code.co_name != "require":
                            origin = origin.tb_next
                        site = origin.tb_frame.f_code.co_name
                        machine.unavailable(f"Modem {machine.flow().phase} failed in {site} "
                                            f"({type(error).__name__}); ownership retained")
                if machine.notice != last:
                    _notify("STATUS=" + machine.notice)
                    last = machine.notice
                if not stop:
                    events.wait(_poll_ms(machine))
        if machine.worker is not None:
            while not machine.worker.joined:
                machine.worker.cancel_expired()
                time.sleep(0.1)
    finally:
        os.close(descriptor)

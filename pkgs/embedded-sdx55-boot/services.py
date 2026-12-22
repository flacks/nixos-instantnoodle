"""Generation-bound systemd handoffs for the single recovery coordinator.

Unit activation is only a process-lifecycle receipt. Modem capabilities, owned
data/IMS bearers, voice qualification and location are separate readiness gates.
No controller reset, radio/APN edit, audio-server restart or reboot lives here.
"""

from dataclasses import asdict, dataclass, fields, replace
import json
import os
from pathlib import Path
import re
import secrets
import stat
import time

import boot
import firmware
import provider
import recovery


# Consumers first. The stable AudioPD and NetworkManager owners are excluded.
STOP_ORDER = (
    "oneplus8-voice-route.service", "oneplus8-voice-runtime.service",
    "oneplus8-voice-pcm.service", "oneplus8-voice-prepare.service",
    "oneplus8-ims.service", "ModemManager.service",
    "embedded-sdx55-online.service", "embedded-sdx55-location-restore.service",
    "embedded-sdx55-runtime.service",
    "embedded-sdx55-efs-service.service",
)
# Once START has already been consumed, these owners finish the admitted
# firmware handshake and the existing intent-aware low-power/online policy.
# This does not grant a new START/reset or enable ModemManager/voice while Off.
BOOTSTRAP_UNITS = (
    "embedded-sdx55-efs-service.service", "embedded-sdx55-runtime.service",
    "embedded-sdx55-online.service",
    "embedded-sdx55-location-restore.service",
)
MANAGER = "org.freedesktop.systemd1"
MANAGER_PATH = "/org/freedesktop/systemd1"
JOB_PREFIX = MANAGER_PATH + "/job/"
BUS = ["busctl", "--system", "--json=short", "--timeout=5"]
IMS_STATE = Path("/run/oneplus8-ims")


def _unit(unit):
    boot.require(type(unit) is str, "Unit is outside the modem generation")
    if unit in STOP_ORDER:
        return unit, None
    match = re.fullmatch(r"([A-Za-z0-9_.-]+)@g([1-9][0-9]{0,19})-([0-9a-f]{32})\.service", unit)
    boot.require(match is not None and match[1] + ".service" in STOP_ORDER
                 and provider._counter(int(match[2])), "Unit is outside the modem generation")
    return match[1] + ".service", (int(match[2]), match[3])


def unit(role, generation, nonce):
    boot.require(role in STOP_ORDER and provider._counter(generation)
                 and type(nonce) is str and bool(re.fullmatch(r"[0-9a-f]{32}", nonce)),
                 "Invalid service generation identity")
    return role[:-8] + f"@g{generation}-{nonce}.service"


def _intent(unit):
    role, _ = _unit(unit)
    enabled = boot.cellular_intent()
    if enabled is None:
        raise recovery.IntentUnavailable("Unknown Cellular intent")
    if not enabled and role not in BOOTSTRAP_UNITS:
        raise recovery.IntentOff("Cellular is off; service start cancelled")


def _json_reply(text, signature):
    try:
        value = json.loads(text, object_pairs_hook=recovery._unique,
                           parse_constant=recovery._finite_json)
    except (ValueError, UnicodeError) as error:
        raise boot.BootFailure("Malformed systemd bus reply") from error
    boot.require(type(value) is dict and set(value) == {"type", "data"}
                 and value["type"] == signature and type(value["data"]) is list,
                 "Unexpected systemd bus reply schema")
    return value["data"]


def _job_path(number):
    return JOB_PREFIX + str(number)


def _job(unit):
    # systemd's D-Bus label escape, verified against the real Unit.Job API.
    label = "".join(chr(c) if chr(c).isascii() and chr(c).isalnum()
                    else f"_{c:02x}" for c in unit.encode("ascii"))
    data = _json_reply(boot.read_command([
        *BUS, "get-property", MANAGER, MANAGER_PATH + "/unit/" + label,
        MANAGER + ".Unit", "Job"]), "(uo)")
    boot.require(len(data) == 2 and provider._counter(data[0], (1 << 32) - 1, zero=True)
                 and data[1] == (_job_path(data[0]) if data[0] else "/"),
                 "Invalid current systemd job")
    return data[0]


def _empty(service):
    """cgroup.events includes descendants; empty cgroup.procs alone does not."""
    return provider._group_empty(service)


def _stopped(service):
    return (service.active in ("inactive", "failed") and not service.main_pid
            and not service.control_pid and _empty(service))


class ActivationProgress(boot.BootFailure):
    """The same invocation advanced while sampling. No receipt is valid yet."""


def _observe(unit):
    _unit(unit)
    before = provider._service(unit)
    job = _job(unit)
    after = provider._service(unit)
    if (before != after and before.invocation and before.invocation == after.invocation
            and before.active == "activating" and after.active in ("activating", "active")
            and (not before.exec_pid or (before.exec_pid, before.started_us)
                 == (after.exec_pid, after.started_us))):
        raise ActivationProgress("Service activation advanced during observation")
    boot.require(before == after, "Service owner changed during observation")
    return after, job


def _manager_ready(current):
    """Replace Type=dbus readiness without reserving one name per instance."""
    def query(method, argument, signature):
        try:
            text = boot.read_command([
                *BUS, "call", "org.freedesktop.DBus", "/org/freedesktop/DBus",
                "org.freedesktop.DBus", method, "s", argument])
        except boot.BootFailure:
            # A disappearing or not-yet-acquired name grants no receipt.
            return None
        values = _json_reply(text, signature)
        boot.require(len(values) == 1 and (
            type(values[0]) is str and bool(re.fullmatch(r":[0-9]+\.[0-9]+", values[0]))
            if signature == "s" else provider._counter(values[0], (1 << 32) - 1)),
            "Invalid ModemManager bus owner reply")
        return values[0]

    owner = query("GetNameOwner", "org.freedesktop.ModemManager1", "s")
    if owner is None:
        return False
    pid = query("GetConnectionUnixProcessID", owner, "u")
    if pid is None:
        return False
    boot.require(pid == current.main_pid == current.exec_pid > 0,
                 "ModemManager bus and service process differ")
    return query("GetNameOwner", "org.freedesktop.ModemManager1", "s") == owner


@dataclass(frozen=True)
class ServiceTicket:
    version: int
    unit: str
    action: str
    attempt: provider.ProviderAttempt
    previous_group: str
    previous_job: int
    deadline_us: int
    nonce: str

    def __post_init__(self):
        _unit(self.unit)
        boot.require(type(self.version) is int and self.version == 3
                     and self.action in ("start", "stop")
                     and type(self.attempt) is provider.ProviderAttempt
                     and self.attempt.unit == self.unit
                     and provider._counter(self.previous_job, (1 << 32) - 1, zero=True)
                     and provider._group_path_valid(self.previous_group, self.unit),
                     "Invalid service action admission")
        boot.require(type(self.deadline_us) is int
                     and self.attempt.not_before_us < self.deadline_us
                     <= self.attempt.not_before_us + 180_000_000
                     and type(self.nonce) is str
                     and bool(re.fullmatch(r"[0-9a-f]{32}", self.nonce)),
                     "Invalid service deadline or nonce")

    def record(self):
        return asdict(self)

    @classmethod
    def from_record(cls, value):
        try:
            boot.require(type(value) is dict and set(value) == {f.name for f in fields(cls)},
                         "Invalid recorded service action schema")
            attempt = value["attempt"]
            boot.require(type(attempt) is dict
                         and set(attempt) == {f.name for f in fields(provider.ProviderAttempt)},
                         "Invalid recorded service generation")
            return cls(**dict(value, attempt=provider.ProviderAttempt(**attempt)))
        except (TypeError, ValueError) as error:
            raise boot.BootFailure("Invalid recorded service action") from error


def _context(ticket):
    context = ticket.attempt
    boot.require(recovery._identity() == (context.boot_id, context.kernel, context.controller),
                 "Service boot, kernel or controller owner changed")
    if ticket.action == "start":
        provider._same_context(context)
        boot.require(_unit(ticket.unit)[1] is None
                     or _unit(ticket.unit)[1][0] == context.generation,
                     "Service instance belongs to another generation")
    else:
        current = recovery._status()
        boot.require(recovery._retired(current) and current.generation == context.generation,
                     "Old service cleanup requires the complete kernel retirement receipt")
        boot.require(_unit(ticket.unit)[1] is None
                     or _unit(ticket.unit)[1][0] == current.context_generation,
                     "Cannot stop a replacement service instance")


def _deadline(ticket):
    now = time.monotonic_ns() // 1000
    boot.require(ticket.attempt.not_before_us <= now <= ticket.deadline_us,
                 "Service action deadline is not current")


def admit(unit, action, generation, *, timeout=120):
    _unit(unit)
    boot.require(action in ("start", "stop") and type(timeout) is int and 1 <= timeout <= 180,
                 "Invalid service action or budget")
    if action == "start":
        _intent(unit)
    identity = recovery._identity()
    before, job = _observe(unit)
    boot.require(job == 0 or (action == "stop" and _unit(unit)[1] is not None),
                 "An earlier service job is still pending")
    if action == "start":
        boot.require(_stopped(before), "Previous service owner is not quiesced")
    boot.require(not (before.main_pid or before.control_pid) or before.group,
                 "Cannot pin the old service process subtree")
    now = time.monotonic_ns() // 1000
    ticket = ServiceTicket(3, unit, action,
        provider.ProviderAttempt(*identity, generation, before.invocation, now, unit),
        before.group, job,
        now + timeout * 1_000_000, secrets.token_hex(16))
    _context(ticket)
    boot.require(_observe(unit) == (before, job), "Service owner changed during admission")
    return ticket


class ServiceJournal(recovery.ActionJournal):
    """The same coordinator record protects both kernel and service intents."""

    @staticmethod
    def _validate(value):
        recovery.ActionJournal._validate(value)
        if value["phase"].startswith("service-"):
            boot.require(value["ticket"] is None
                         and "service_action" in value["details"]
                         and "service_job" in value["details"]
                         and type(value["details"].get("service_call_joined")) is bool,
                         "Incomplete service journal")
            ServiceTicket.from_record(value["details"]["service_action"])
            job = value["details"]["service_job"]
            boot.require(job is None or provider._counter(job, (1 << 32) - 1),
                         "Invalid recorded systemd job")

    def save(self, phase, ticket, details):
        current = self.read()
        boot.require(current is None or current["phase"] != "service-dispatch",
                     "Unresolved service action cannot be replaced")
        super().save(phase, ticket, details)

    def arm_service(self, ticket):
        current = self.read()
        details = dict(current["details"] if current else {},
                       service_action=ticket.record(), service_job=None,
                       service_call_joined=False)
        details.pop("service_receipt", None)
        details.pop("service_failure", None)
        self.save("service-dispatch", None, details)

    def current_service(self, ticket):
        state = self.read()
        boot.require(state is not None and state["phase"] == "service-dispatch"
                     and state["details"]["service_action"] == ticket.record(),
                     "Service action journal owner changed")
        return state

    def call_joined(self, ticket):
        state = self.current_service(ticket)
        self._write(dict(state, details=dict(state["details"], service_call_joined=True)))

    def job_submitted(self, ticket, job):
        state = self.current_service(ticket)
        boot.require(state["details"]["service_call_joined"]
                     and state["details"]["service_job"] is None,
                     "Systemd job already submitted")
        self._write(dict(state, details=dict(state["details"], service_job=job)))


def dispatch(ticket, journal, lock_fd):
    firmware._lock(lock_fd)
    journal.arm_service(ticket)  # Fsync before the only manager method call.
    _context(ticket)
    before, job = _observe(ticket.unit)
    boot.require(job == ticket.previous_job and before.invocation == ticket.attempt.previous_invocation,
                 "Service owner changed before effect")
    if ticket.action == "start":
        boot.require(_stopped(before), "Old service process is not joined")
        _intent(ticket.unit)
    _context(ticket)
    _deadline(ticket)
    remaining = (ticket.deadline_us - time.monotonic_ns() // 1000) / 1_000_000
    boot.require(remaining > 0, "Service action deadline leaves no command budget")
    mode = "replace" if ticket.action == "stop" and _unit(ticket.unit)[1] is not None else "fail"
    status, reply = boot.command([
        *BUS, "call", MANAGER, MANAGER_PATH, MANAGER + ".Manager",
        "StartUnit" if ticket.action == "start" else "StopUnit", "ss", ticket.unit, mode],
        min(5, remaining),
        capture=True, pass_fds=(lock_fd,))
    journal.call_joined(ticket)  # Only a terminal method process proves this.
    boot.require(status == 0, "Service manager reply lost; observe without replay")
    data = _json_reply(reply, "o")
    boot.require(len(data) == 1 and type(data[0]) is str
                 and bool(re.fullmatch(re.escape(JOB_PREFIX) + r"[1-9][0-9]{0,9}", data[0])),
                 "Invalid submitted systemd job")
    job = int(data[0][len(JOB_PREFIX):])
    boot.require(provider._counter(job, (1 << 32) - 1), "Systemd job out of range")
    journal.job_submitted(ticket, job)


@dataclass(frozen=True)
class ServiceReceipt:
    unit: str
    action: str
    generation: int
    invocation: str
    pid: int
    started_us: int
    group: str
    previous_group: str


class ServiceRejected(boot.BootFailure):
    """A known finished job failed; no process/manager effect remains unknown."""

    def __init__(self, ticket):
        self.unit, self.generation = ticket.unit, ticket.attempt.generation
        super().__init__("Generation-owned service startup finished without a usable owner")


def _pending(ticket):
    _deadline(ticket)
    return None


def _final_observation(ticket, journal, state, current):
    _context(ticket)
    boot.require(_observe(ticket.unit) == (current, 0), "Service owner changed before receipt")
    boot.require(journal.current_service(ticket) == state, "Service journal changed before receipt")


def finish(ticket, journal):
    """Reconcile completed ownership, including after Off or a wait timeout.

    This observation grants no new service start or radio enable. Unknown
    jobs retain their deadline/ownership; an actually late start cannot qualify.
    """
    state = journal.current_service(ticket)
    _context(ticket)
    boot.require(time.monotonic_ns() // 1000 >= ticket.attempt.not_before_us,
                 "Service observation predates admission")
    if not state["details"]["service_call_joined"]:
        return _pending(ticket)
    try:
        current, job = _observe(ticket.unit)
    except ActivationProgress:
        if ticket.action != "start" or state["details"]["service_job"] is None:
            raise
        return _pending(ticket)
    if job:
        boot.require(state["details"]["service_job"] in (None, job),
                     "A replacement service job is pending")
        return _pending(ticket)
    if ticket.action == "stop":
        unloaded = (current.invocation == "" and current.active == "inactive"
            and current.substate == "dead" and current.result == "success"
            and not current.exec_pid and not current.started_us and not current.group
            and current.exit_code == current.exit_status == 0)
        boot.require(current.invocation == ticket.attempt.previous_invocation or unloaded
                     or _unit(ticket.unit)[1] is not None,
                     "Stopped service owner changed")
        # A lost StopUnit reply may still be queued at the manager. Do not
        # start replacement clients on the strength of a coincidental exit.
        if (state["details"]["service_job"] is None or not _stopped(current)
                or not _empty(replace(current, group=ticket.previous_group))):
            return _pending(ticket)
    else:
        if (state["details"]["service_job"] is not None and _stopped(current)
                and _empty(replace(current, group=ticket.previous_group))):
            _final_observation(ticket, journal, state, current)
            journal._write(dict(state, phase="service-rejected", details=dict(state["details"],
                service_failure=dict(unit=ticket.unit, generation=ticket.attempt.generation,
                                     invocation=current.invocation))))
            raise ServiceRejected(ticket)
        if current.invocation == ticket.attempt.previous_invocation:
            boot.require(_stopped(current), "A fresh service owner is required")
            return _pending(ticket)
        boot.require(ticket.attempt.not_before_us <= current.started_us
                     <= min(ticket.deadline_us, time.monotonic_ns() // 1000),
                     "Service start is not fresh or exceeds its deadline")
        boot.require(current.active not in ("inactive", "failed"), "New service owner failed")
        if current.active == "activating":
            return _pending(ticket)
        provider._usable(current)
        if current.substate == "exited":
            boot.require(_empty(current), "Finite service still owns child processes")
        if _unit(ticket.unit)[0] == "ModemManager.service" and not _manager_ready(current):
            return _pending(ticket)
    _final_observation(ticket, journal, state, current)
    receipt = ServiceReceipt(ticket.unit, ticket.action, ticket.attempt.generation,
                              current.invocation, current.exec_pid, current.started_us,
                              current.group, ticket.previous_group)
    journal._write(dict(state, phase="service-applied",
                        details=dict(state["details"], service_receipt=asdict(receipt))))
    return receipt


def gate(unit, journal):
    """Read-only ExecCondition: only the durably submitted current job runs.

    StartUnit returns before systemd finishes this condition. Wait briefly for
    the coordinator to persist that reply, without becoming another journal
    writer. Lost replies fail closed rather than admitting an unowned start.
    """
    _unit(unit)
    invocation = os.environ.get("INVOCATION_ID", "")
    boot.require(provider._invocation(invocation), "Missing service gate invocation")
    deadline = time.monotonic_ns() // 1000 + 5_000_000
    for _ in range(100):
        state = journal.read()
        boot.require(state is not None and state["phase"] == "service-dispatch",
                     "No current service start admission")
        ticket = ServiceTicket.from_record(state["details"]["service_action"])
        boot.require(ticket.unit == unit and ticket.action == "start",
                     "Service gate admission belongs to another owner")
        if "flow" in state["details"]:
            flow = state["details"]["flow"]
            boot.require(type(flow) is dict and flow.get("phase") == "services"
                         and _unit(unit)[1] == (flow.get("generation"), flow.get("nonce")),
                         "Coordinator revoked this service generation")
        _deadline(ticket)
        boot.require(time.monotonic_ns() // 1000 < deadline,
                     "Service gate manager receipt deadline expired")
        job = state["details"]["service_job"]
        if state["details"]["service_call_joined"] and job is not None:
            break
        time.sleep(0.05)
    else:
        raise boot.BootFailure("Service gate manager receipt deadline expired")
    _context(ticket)
    _intent(unit)
    condition = provider._service(unit)
    boot.require(condition.invocation == invocation != ticket.attempt.previous_invocation
                 and condition.control_pid == os.getpid()
                 and condition.active == "activating", "Service gate process owner changed")
    boot.require(_job(unit) == job, "Service gate systemd job changed")
    _context(ticket)
    _deadline(ticket)
    current = journal.current_service(ticket)
    boot.require(current["details"]["service_job"] == job
                 and provider._service(unit) == condition,
                 "Service gate admission changed before startup")


def gate_child(unit):
    try:
        _unit(unit)
    except boot.BootFailure as error:
        raise boot.BootFailure("Invalid service gate arguments") from error
    boot.require(os.geteuid() == 0, "Service generation gate requires root")
    gate(unit, ServiceJournal(boot.STATE / "operational.json"))


def _retirement_proof(generation, journal, deadline, units=None):
    """No service execution grant, old clients or ModemManager bus owner."""
    boot.require(provider._counter(generation), "Invalid IMS retirement generation")
    state = journal.read()
    boot.require(state is not None and state["phase"] not in (
        "kernel-dispatch", "service-dispatch"), "A competing execution grant is still pending")
    identity = recovery._identity()
    current = recovery._status()
    boot.require(recovery._retired(current) and current.generation == generation,
                 "IMS marker retirement requires the full kernel DMA retirement receipt")
    units = STOP_ORDER if units is None else units
    boot.require(type(units) is tuple and len(units) == len(STOP_ORDER)
                 and {_unit(name)[0] for name in units} == set(STOP_ORDER),
                 "Incomplete old service generation")
    if units != STOP_ORDER:
        identities = {_unit(name)[1] for name in units}
        boot.require(len(identities) == 1 and None not in identities
                     and next(iter(identities))[0] == current.context_generation,
                     "Old service namespace does not match hardware retirement")
    owners = []
    for unit in units:
        boot.require(time.monotonic_ns() < deadline, "IMS retirement observation deadline expired")
        owner, job = _observe(unit)
        boot.require(not job and _stopped(owner), "Old modem service is not joined")
        owners.append(owner)
    data = _json_reply(boot.read_command([
        *BUS, "call", "org.freedesktop.DBus", "/org/freedesktop/DBus",
        "org.freedesktop.DBus", "NameHasOwner", "s", "org.freedesktop.ModemManager1"]), "b")
    boot.require(data == [False] and len(data) == 1 and type(data[0]) is bool,
                 "An old or replacement ModemManager bus owner remains")
    boot.require(time.monotonic_ns() < deadline, "IMS retirement observation deadline expired")
    boot.require(recovery._identity() == identity and journal.read() == state,
                 "IMS retirement owner or execution grants changed")
    after = recovery._status()
    boot.require(recovery._retired(after) and after.generation == generation,
                 "IMS retirement hardware boundary changed")
    return identity, current.context_generation, state, tuple(owners)


def _marker(directory, name, owner_uid):
    try:
        value = os.stat(name, dir_fd=directory, follow_symlinks=False)
    except FileNotFoundError:
        return None
    # This is the exact existing 81voltd empty crash-marker schema. Unknown
    # contents/links are never interpreted as disposable modem state.
    boot.require(stat.S_ISREG(value.st_mode) and value.st_uid == owner_uid
                 and stat.S_IMODE(value.st_mode) == 0o600 and value.st_size == 0
                 and value.st_nlink in (1, 2), "Unrecognized IMS ownership marker")
    return value


@dataclass(frozen=True)
class IMSRetirementReceipt:
    boot_id: str
    kernel: str
    controller: str
    generation: int
    retired_generation: int
    archived: bool
    inode: int


def retire_ims_marker(generation, journal, lock_fd, *, units=None):
    """Retire only the obsolete empty IMS marker, preserving its inode.

    A completed hardware fence and joined old clients invalidate their old
    bearers. Keep crash evidence in the same private directory. Link/unlink
    cannot overwrite an archive and is recoverable after either crash point.
    Voice qualification and GNSS permission journals are never touched.
    """
    firmware._lock(lock_fd)
    deadline = time.monotonic_ns() + 30_000_000_000
    proof = _retirement_proof(generation, journal, deadline, units)
    old_generation = proof[1]
    try:
        directory = os.open(IMS_STATE, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW | os.O_CLOEXEC)
    except FileNotFoundError:
        boot.require(_retirement_proof(generation, journal, deadline, units) == proof,
                     "IMS retirement proof changed")
        return IMSRetirementReceipt(*proof[0], generation, old_generation, False, 0)
    try:
        parent = os.fstat(directory)
        boot.require(parent.st_uid == journal.owner_uid and not parent.st_mode & 0o077,
                     "Unsafe IMS marker directory")
        archive = f".retired-generation-{old_generation}.marker"

        def directory_current():
            current = IMS_STATE.stat(follow_symlinks=False)
            boot.require(stat.S_ISDIR(current.st_mode)
                         and (current.st_dev, current.st_ino) == (parent.st_dev, parent.st_ino)
                         and current.st_uid == journal.owner_uid and not current.st_mode & 0o077,
                         "IMS marker directory owner changed")

        directory_current()

        def markers():
            return (_marker(directory, "unclean", journal.owner_uid),
                    _marker(directory, archive, journal.owner_uid))

        source, retired = markers()
        if source is None:
            boot.require(retired is None or retired.st_nlink == 1,
                         "Unexpected retired IMS marker links")
        else:
            if retired is None:
                boot.require(source.st_nlink == 1, "Unexpected IMS marker links")
                os.link("unclean", archive, src_dir_fd=directory, dst_dir_fd=directory,
                        follow_symlinks=False)
                os.fsync(directory)
            source, retired = markers()
            boot.require(source is not None and retired is not None
                         and (source.st_dev, source.st_ino) == (retired.st_dev, retired.st_ino)
                         and source.st_nlink == retired.st_nlink == 2,
                         "IMS archive belongs to another ownership marker")
            boot.require(_retirement_proof(generation, journal, deadline, units) == proof,
                         "IMS retirement proof changed before unlink")
            directory_current()
            # Re-read through the pinned directory after all slow observations.
            boot.require(markers() == (source, retired), "IMS marker changed before unlink")
            os.unlink("unclean", dir_fd=directory)
            os.fsync(directory)
        source, retired = markers()
        boot.require(source is None and (retired is None or retired.st_nlink == 1),
                     "IMS marker retirement did not complete")
        boot.require(_retirement_proof(generation, journal, deadline, units) == proof,
                     "IMS retirement proof changed before receipt")
        directory_current()
        return IMSRetirementReceipt(*proof[0], generation, old_generation, retired is not None,
                                    retired.st_ino if retired else 0)
    finally:
        os.close(directory)

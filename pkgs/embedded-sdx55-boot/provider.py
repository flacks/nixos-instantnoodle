"""Observe generation-bound runtime firmware ACKs; no service or reset effects.

The coordinator journals admission before starting one new provider invocation,
then persists its pinned owner. A normal finite exit retains the ACK receipt.
Neither this receipt nor systemd activation establishes DATA/voice Serving.
"""

from dataclasses import dataclass, fields
from pathlib import Path, PurePosixPath
import re
import time

import boot
import firmware
from kernel_control import ProtocolError, StatusFile, U64_MAX

UNIT = "embedded-sdx55-runtime.service"
BOOT_ID = Path("/proc/sys/kernel/random/boot_id")
CGROUP = Path("/sys/fs/cgroup")
PROPERTIES = (
    "InvocationID", "MainPID", "ControlPID", "ActiveState", "SubState", "Result",
    "ExecMainPID", "ExecMainCode", "ExecMainStatus",
    "ExecMainStartTimestampMonotonic", "ControlGroup",
)


def _counter(value, maximum=U64_MAX, zero=False):
    return type(value) is int and (0 if zero else 1) <= value <= maximum


def _invocation(value, empty=False):
    return type(value) is str and (bool(re.fullmatch(r"[0-9a-f]{32}", value))
                                  or (empty and value == ""))


@dataclass(frozen=True)
class ProviderAttempt:
    boot_id: str
    kernel: str
    controller: str
    generation: int
    previous_invocation: str
    not_before_us: int
    unit: str = UNIT

    def __post_init__(self):
        boot.require(type(self.boot_id) is str and bool(re.fullmatch(
            r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", self.boot_id)),
            "Invalid provider boot identity")
        boot.require(all(type(v) is str and Path(v).is_absolute()
                         for v in (self.kernel, self.controller)),
                     "Invalid provider kernel or controller identity")
        boot.require(_counter(self.generation) and _counter(self.not_before_us)
                     and _invocation(self.previous_invocation, empty=True),
                     "Invalid provider admission")
        boot.require(type(self.unit) is str and bool(re.fullmatch(
            r"[A-Za-z0-9_.@:-]+\.service", self.unit)), "Invalid provider unit identity")


@dataclass(frozen=True)
class ProviderOwner:
    attempt: ProviderAttempt
    invocation: str
    pid: int
    started_us: int

    def __post_init__(self):
        boot.require(type(self.attempt) is ProviderAttempt and _invocation(self.invocation)
                     and self.invocation != self.attempt.previous_invocation
                     and _counter(self.pid, (1 << 31) - 1)
                     and _counter(self.started_us)
                     and self.started_us >= self.attempt.not_before_us,
                     "Invalid fresh provider owner")


@dataclass(frozen=True)
class ProviderReceipt:
    owner: ProviderOwner
    module_sha256: str
    acknowledged_bytes: int

    @property
    def generation(self):
        return self.owner.attempt.generation


@dataclass(frozen=True)
class _Service:
    invocation: str
    main_pid: int
    control_pid: int
    active: str
    substate: str
    result: str
    exec_pid: int
    exit_code: int
    exit_status: int
    started_us: int
    group: str


def _number(text, maximum):
    boot.require(type(text) is str and bool(re.fullmatch(r"0|[1-9][0-9]{0,19}", text)),
                 "Invalid runtime provider numeric property")
    value = int(text)
    boot.require(value <= maximum, "Runtime provider property out of range")
    return value


def _group_path_valid(group, unit):
    return type(group) is str and (group == "" or (group.startswith("/")
        and str(PurePosixPath(group)) == group and ".." not in PurePosixPath(group).parts
        and group.endswith("/" + unit)))


def _service(unit=UNIT):
    boot.require(type(unit) is str and bool(re.fullmatch(r"[A-Za-z0-9_.@:-]+\.service", unit)),
                 "Invalid service unit")
    output = boot.read_command(["systemctl", "show", unit,
                               *["--property=" + name for name in PROPERTIES]])
    data = {}
    for line in output.splitlines():
        key, separator, value = line.partition("=")
        boot.require(separator and key in PROPERTIES and key not in data,
                     "Invalid runtime provider property schema")
        data[key] = value
    boot.require(set(data) == set(PROPERTIES), "Incomplete runtime provider properties")
    boot.require(_invocation(data["InvocationID"], empty=True),
                 "Invalid runtime provider invocation")
    group = data["ControlGroup"]
    boot.require(_group_path_valid(group, unit), "Unexpected runtime provider cgroup")
    return _Service(data["InvocationID"], _number(data["MainPID"], (1 << 31) - 1),
        _number(data["ControlPID"], (1 << 31) - 1), data["ActiveState"],
        data["SubState"], data["Result"], _number(data["ExecMainPID"], (1 << 31) - 1),
        _number(data["ExecMainCode"], (1 << 31) - 1),
        _number(data["ExecMainStatus"], (1 << 31) - 1),
        _number(data["ExecMainStartTimestampMonotonic"], U64_MAX), group)


def _group_empty(service):
    if not service.group:
        return True
    try:
        values = {}
        for line in (CGROUP / service.group.lstrip("/") / "cgroup.events").read_text().splitlines():
            key, value = line.split()
            boot.require(key not in values, "Duplicate runtime provider cgroup event")
            values[key] = value
        boot.require(values.get("populated") in ("0", "1"),
                     "No descendant runtime provider process proof")
        return values["populated"] == "0"
    except FileNotFoundError:
        # systemd removes the cgroup after joining the whole subtree. A
        # remaining directory without events cannot establish quiescence.
        return not (CGROUP / service.group.lstrip("/")).exists()
    except ValueError as error:
        raise boot.BootFailure("Malformed runtime provider cgroup events") from error


def _quiesced(service):
    return (not service.main_pid and not service.control_pid
            and (service.active in ("inactive", "failed")
                 or (service.active == "active" and service.substate == "exited"))
            and _group_empty(service))


def _usable(service):
    live = (service.active in ("activating", "active")
            and service.substate in ("start", "start-post", "running")
            and service.main_pid == service.exec_pid > 0
            and service.exit_code == service.exit_status == 0)
    finished = (service.active == "active" and service.substate == "exited"
                and not service.main_pid and not service.control_pid
                and service.exec_pid > 0 and service.exit_code == 1
                and service.exit_status == 0 and _group_empty(service))
    boot.require(service.result == "success" and (live or finished),
                 "Runtime provider is neither live nor successfully completed")


def _context(expected_generation):
    boot.require(_counter(expected_generation), "Invalid provider modem generation")
    controller = firmware._owner()
    try:
        with StatusFile(boot.PCI) as source:
            current = firmware._current(source.read(), expected_generation)
            boot.require(current.phase == "transport-ready" and current.transport_ready,
                         "Runtime provider requires current Mission transport")
    except ProtocolError as error:
        raise boot.BootFailure("Invalid runtime provider modem status") from error
    return BOOT_ID.read_text().strip(), boot.KERNEL, str(controller)


def _same_context(attempt):
    boot.require(type(attempt) is ProviderAttempt
                 and _context(attempt.generation) == (
                     attempt.boot_id, attempt.kernel, attempt.controller),
                 "Runtime provider boot, kernel or controller changed")


def admit(expected_generation, *, unit=UNIT):
    """Return an observation to journal before one coordinator-owned start."""
    pattern = re.escape(UNIT[:-8]) + r"@g([1-9][0-9]{0,19})-[0-9a-f]{32}\.service"
    instance = re.fullmatch(pattern, unit) if type(unit) is str else None
    boot.require(unit == UNIT or (instance and int(instance[1]) == expected_generation),
                 "Wrong runtime provider unit generation")
    context = _context(expected_generation)
    previous = _service(unit)
    boot.require(_quiesced(previous), "Previous runtime provider is not quiesced")
    not_before = time.monotonic_ns() // 1000
    attempt = ProviderAttempt(*context, expected_generation,
                              previous.invocation, not_before, unit)
    _same_context(attempt)
    boot.require(_service(unit) == previous, "Runtime provider changed during admission")
    return attempt


def _same_owner(owner, service):
    boot.require(type(owner) is ProviderOwner
                 and (service.invocation, service.exec_pid, service.started_us)
                 == (owner.invocation, owner.pid, owner.started_us),
                 "Runtime provider process generation changed")
    _usable(service)


def pin(attempt):
    """Pin the new invocation, or report not-started without reading old logs."""
    _same_context(attempt)
    service = _service(attempt.unit)
    if service.invocation == attempt.previous_invocation:
        boot.require(_quiesced(service), "A fresh runtime provider invocation is required")
        _same_context(attempt)
        return None
    _usable(service)
    boot.require(service.started_us >= attempt.not_before_us
                 and service.started_us <= time.monotonic_ns() // 1000,
                 "Runtime provider start is not fresh for this generation")
    owner = ProviderOwner(attempt, service.invocation, service.exec_pid, service.started_us)
    _same_context(attempt)
    _same_owner(owner, _service(attempt.unit))
    return owner


@dataclass(frozen=True)
class MissedModule:
    owner: ProviderOwner
    closed_ms: int


def _missed_module(owner, log):
    lines = log.splitlines()
    marker = "runtime window expired module_requests=0 server_check=1 hw_ack=1 sw_ack=1 listener_empty=1"
    if (len(lines) < 3 or lines[-2] != marker or lines.count(marker) != 1
            or boot.MODULE in log or log.count("runtime closed ") != 1):
        return None
    start = re.fullmatch(
        r"runtime module advertised uptime_ms=([0-9]{1,16}) service=4096 version=3 "
        r"node=[0-9]+ port=[0-9]+ file_size=605940 sha256=" + boot.MODULE_SHA256, lines[0])
    end = re.fullmatch(
        r"runtime closed checks=[1-9][0-9]* reads=[1-9][0-9]* packets=[1-9][0-9]* "
        r"wire_bytes=[1-9][0-9]* request_filesystem_ops=0 uptime_ms=([0-9]{1,16})", lines[-1])
    if (start and end and owner.started_us // 1000 <= int(start[1])
            and int(start[1]) + 120_000 <= int(end[1]) <= time.monotonic_ns() // 1_000_000):
        return MissedModule(owner, int(end[1]))
    return None


def observe(owner):
    """Return a current ACK, a proven missed window, or an unresolved observation."""
    boot.require(type(owner) is ProviderOwner, "Missing pinned runtime provider owner")
    _same_context(owner.attempt)
    before = _service(owner.attempt.unit)
    _same_owner(owner, before)
    log = boot.read_command(["journalctl", "-b",
        "_SYSTEMD_INVOCATION_ID=" + owner.invocation, "_PID=" + str(owner.pid),
        "_TRANSPORT=stdout", "-o", "cat", "--no-pager"])
    acknowledged = ("runtime module advertised " in log
                    and boot.runtime_acknowledged(log))
    _same_context(owner.attempt)
    _same_owner(owner, _service(owner.attempt.unit))
    if not acknowledged:
        return _missed_module(owner, log) if before.substate == "exited" else None
    return ProviderReceipt(owner, boot.MODULE_SHA256,
                           sum(size for _, size in boot.MODULE_RANGES))


def acknowledge(owner):
    result = observe(owner)
    return result if type(result) is ProviderReceipt else None


def restore_owner(value):
    """Decode an exact coordinator journal object, then require live rechecks."""
    try:
        boot.require(type(value) is dict
                     and set(value) == {f.name for f in fields(ProviderOwner)},
                     "Invalid recorded provider owner schema")
        attempt = value["attempt"]
        boot.require(type(attempt) is dict
                     and set(attempt) == {f.name for f in fields(ProviderAttempt)},
                     "Invalid recorded provider admission schema")
        return ProviderOwner(**dict(value, attempt=ProviderAttempt(**attempt)))
    except (TypeError, ValueError) as error:
        raise boot.BootFailure("Invalid recorded runtime provider owner") from error

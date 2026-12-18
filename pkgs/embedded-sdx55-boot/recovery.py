"""Durable single-writer kernel actions; service/intent reconciliation follows.

An applied action is not firmware or service readiness. Unknown effects retain
their owner and must be observed, never replayed on the strength of a lost reply.
"""

from dataclasses import asdict, dataclass, fields
from enum import Enum
import json
import os
from pathlib import Path
import re
import secrets
import signal
import stat
import subprocess
import sys
import tempfile
import time

import boot
import firmware
import provider
from kernel_control import Action, ActionReplyLost, ProtocolError, RuntimeStatus, StatusFile, U64_MAX, encode_action, parse_status, write_action

BOOT_ID = Path("/proc/sys/kernel/random/boot_id")
MAX_JOURNAL = 65536


class IntentOff(boot.BootFailure):
    pass


class IntentUnavailable(boot.BootFailure):
    pass


class Resolution(Enum):
    WAIT = "wait"
    NOT_APPLIED = "not-applied"
    APPLIED = "applied"
    REJECTED = "rejected"
    UNAVAILABLE = "unavailable"


def _intent():
    try:
        value = boot.desired_enabled()
    except (boot.BootFailure, OSError, ValueError) as error:
        raise IntentUnavailable("Unknown Cellular intent") from error
    if type(value) is not bool:
        raise IntentUnavailable("Unknown Cellular intent")
    if not value:
        raise IntentOff("Cellular is off; kernel action cancelled")


def _retired(status):
    return (status.phase == "old-retired" and not status.detached and not status.initializing
        and status.generation == status.context_generation + 1
        and status.source_generation == status.context_generation
        == status.retired_generation == status.joined_generation
        and status.handoff_generation == status.generation and status.result == 0
        and status.reset_attempted and status.effect_consumed and status.dma_fenced
        and status.old_retired and status.retirement_verified
        and status.blocked and not status.irqs_enabled)


def _admissible(action, expected, reason, status):
    boot.require(type(status) is RuntimeStatus and not status.detached
                 and not status.initializing and status.core_registered
                 and status.irqs_registered, "Incomplete kernel recovery owner")
    if action is Action.START:
        if reason == "cold-start":
            valid = (expected == status.generation == status.context_generation == 1
                and status.phase == "booting" and status.source_generation == 0
                and status.start_generation == 0 and not status.start_attempted
                and status.power_up_generation == 0 and not status.irqs_enabled
                and not status.blocked and not status.requested
                and not status.effect_consumed and not status.old_retired
                and not status.retirement_verified and not status.dma_fenced)
        else:
            valid = (reason == "handback-start" and status.generation == expected
                     and status.start_generation < expected and _retired(status))
        boot.require(valid, "Kernel startup is not a fresh admitted context")
        return
    if action is Action.RECOVER and reason == "runtime-missed":
        firmware._current(status, expected)
        boot.require(expected < U64_MAX and status.phase == "transport-ready"
                     and status.transport_ready, "Runtime failure needs current Mission")
        return
    boot.require(action is Action.RECOVER and expected < U64_MAX
                 and status.generation == status.context_generation == expected
                 and not status.transport_ready, "No current hardware recovery admission")
    if reason == "kernel-request":
        valid = (status.requested and status.phase in (
            "booting", "transport-ready", "starting", "start-failed"))
    else:
        valid = (reason == "loader-debug" and status.phase in ("booting", "starting")
            and status.start_generation == status.power_up_generation == expected
            and status.start_attempted and status.start_result == 0)
    boot.require(valid, "No current hardware failure evidence")


def _identity():
    controller = firmware._owner()
    return BOOT_ID.read_text().strip(), boot.KERNEL, str(controller)


def _status():
    try:
        with StatusFile(boot.PCI) as source:
            value = source.read()
    except ProtocolError as error:
        raise boot.BootFailure("Invalid kernel recovery status") from error
    boot.require(type(value) is RuntimeStatus, "Kernel recovery owner is unavailable")
    return value


@dataclass(frozen=True)
class ActionTicket:
    version: int
    boot_id: str
    kernel: str
    controller: str
    action: Action
    expected_generation: int
    reason: str
    nonce: str
    created_ns: int
    deadline_ns: int
    before: RuntimeStatus

    def __post_init__(self):
        boot.require(type(self.version) is int and self.version == 1,
                     "Invalid action ticket version")
        boot.require(type(self.boot_id) is str and bool(re.fullmatch(
            r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", self.boot_id)),
            "Invalid action ticket boot identity")
        boot.require(all(type(p) is str and Path(p).is_absolute()
                         for p in (self.kernel, self.controller)), "Invalid action owner paths")
        boot.require(type(self.nonce) is str and bool(re.fullmatch(r"[0-9a-f]{32}", self.nonce)),
                     "Invalid action ticket nonce")
        boot.require(type(self.created_ns) is int and type(self.deadline_ns) is int
                     and 0 < self.created_ns < self.deadline_ns <= U64_MAX
                     and self.deadline_ns - self.created_ns <= 180_000_000_000,
                     "Invalid absolute kernel action deadline")
        try:
            encode_action(self.action, self.expected_generation)
            boot.require(type(self.before) is RuntimeStatus
                         and parse_status(json.dumps(asdict(self.before)).encode()) == self.before,
                         "Invalid action source status")
        except (TypeError, ValueError) as error:
            raise boot.BootFailure("Invalid kernel action ticket") from error
        _admissible(self.action, self.expected_generation, self.reason, self.before)

    def record(self):
        return dict(asdict(self), action=self.action.value)

    @classmethod
    def from_record(cls, value):
        try:
            boot.require(type(value) is dict and set(value) == {f.name for f in fields(cls)},
                         "Invalid action ticket schema")
            before = parse_status(json.dumps(value["before"], allow_nan=False).encode())
            return cls(**dict(value, action=Action(value["action"]), before=before))
        except (TypeError, ValueError) as error:
            raise boot.BootFailure("Invalid recorded kernel action") from error


def prepare_action(action, expected_generation, *, failure=None, timeout=120):
    _intent()
    boot.require(type(timeout) is int and 1 <= timeout <= 180, "Invalid kernel action budget")
    identity = _identity()
    status = _status()
    if action is Action.START:
        boot.require(failure is None, "Unexpected startup failure evidence")
        reason = "cold-start" if expected_generation == 1 else "handback-start"
    else:
        debug = (type(failure) is firmware.TransferFailure
            and type(failure.generation) is int and type(failure.exit_status) is int
            and failure.generation == expected_generation and failure.exit_status == boot.DEBUG_MODE)
        if type(failure) is provider.MissedModule:
            boot.require(failure.owner.attempt.generation == expected_generation
                         and provider.observe(failure.owner) == failure,
                         "Runtime window failure changed before admission")
            reason = "runtime-missed"
        else:
            boot.require(failure is None or debug, "Invalid hardware failure evidence")
            reason = "kernel-request" if status.requested else "loader-debug" if debug else "none"
    now = time.monotonic_ns()
    ticket = ActionTicket(1, *identity, action, expected_generation, reason,
                          secrets.token_hex(16), now, now + timeout * 1_000_000_000, status)
    boot.require(_identity() == identity, "Kernel action owner changed during admission")
    return ticket


def classify(ticket, current, *, joined):
    """Observe the kernel result; this function grants no reset or service effect."""
    boot.require(type(ticket) is ActionTicket and type(joined) is bool,
                 "Missing kernel action ownership proof")
    if type(current) is not RuntimeStatus or current.detached or current.initializing:
        return Resolution.UNAVAILABLE
    expected = ticket.expected_generation
    if ticket.action is Action.START:
        if current.generation != expected:
            return Resolution.UNAVAILABLE
        if current.start_generation == expected:
            if current.start_result == -115:
                return Resolution.WAIT
            if current.start_result != 0:
                return Resolution.REJECTED if joined else Resolution.WAIT
            valid = (current.context_generation == current.power_up_generation == expected
                and current.start_attempted and not current.blocked and not current.requested
                and current.core_registered and current.irqs_registered and current.irqs_enabled
                and current.phase in ("booting", "starting", "transport-ready")
                and (current.phase != "transport-ready" or current.transport_ready))
            if not joined:
                return Resolution.WAIT
            return Resolution.APPLIED if valid else Resolution.UNAVAILABLE
        try:
            _admissible(ticket.action, expected, ticket.reason, current)
        except boot.BootFailure:
            return Resolution.UNAVAILABLE
        return Resolution.NOT_APPLIED if joined else Resolution.WAIT
    if (current.generation == expected + 1 and current.context_generation == expected
            and current.source_generation == expected and current.effect_consumed):
        if _retired(current):
            return Resolution.APPLIED if joined else Resolution.WAIT
        if current.phase == "unavailable" or current.result not in (0, -115):
            return Resolution.UNAVAILABLE
        return Resolution.WAIT
    if current.generation != expected or current.context_generation != expected:
        return Resolution.UNAVAILABLE
    if not joined:
        return Resolution.WAIT
    if current.phase == "unavailable":
        return Resolution.UNAVAILABLE
    # The PCIe owner may have quiesced MHI before refusing a reset.
    # An unchanged generation alone cannot reauthorize provider observation.
    # Handle a completed handback above, even though the old link is blocked.
    if ticket.reason == "runtime-missed" and not current.transport_ready:
        return Resolution.UNAVAILABLE
    previous = ticket.before
    receipt_fields = ("generation", "context_generation", "source_generation", "result",
        "reset_attempted", "effect_consumed", "dma_fenced", "old_retired",
        "retirement_verified", "handoff_generation", "retired_generation", "joined_generation")
    if all(getattr(current, f) == getattr(previous, f) for f in receipt_fields):
        return Resolution.NOT_APPLIED
    no_effect = (current.source_generation == expected and not current.effect_consumed
        and not current.reset_attempted and current.result < 0 and current.result != -115
        and current.abort_result == -61 and not current.dma_fenced
        and not current.old_retired and not current.retirement_verified)
    return Resolution.NOT_APPLIED if no_effect else Resolution.UNAVAILABLE


def _unique(pairs):
    value = {}
    for key, item in pairs:
        boot.require(key not in value, "Duplicate recovery journal field")
        value[key] = item
    return value


def _finite_json(_value):
    raise ValueError("Non-finite recovery journal value")


class ActionJournal:
    """One private atomic coordinator record, including its in-flight action."""

    def __init__(self, path, *, owner_uid=0):
        self.path, self.owner_uid = Path(path), owner_uid

    def read(self):
        try:
            descriptor = os.open(self.path, os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
        except FileNotFoundError:
            return None
        with os.fdopen(descriptor, "rb") as source:
            mode = os.fstat(source.fileno())
            boot.require(stat.S_ISREG(mode.st_mode) and mode.st_uid == self.owner_uid
                         and not mode.st_mode & 0o077 and mode.st_nlink == 1,
                         "Unsafe recovery journal ownership")
            raw = source.read(MAX_JOURNAL + 1)
        boot.require(0 < len(raw) <= MAX_JOURNAL, "Invalid recovery journal size")
        try:
            value = json.loads(raw, object_pairs_hook=_unique, parse_constant=_finite_json)
        except (ValueError, UnicodeError) as error:
            raise boot.BootFailure("Malformed recovery journal") from error
        self._validate(value)
        return value

    @staticmethod
    def _validate(value):
        boot.require(type(value) is dict and set(value) == {"version", "phase", "ticket", "details"}
                     and type(value["version"]) is int and value["version"] == 1
                     and type(value["phase"]) is str and 0 < len(value["phase"]) < 64
                     and type(value["details"]) is dict, "Invalid recovery journal schema")
        if value["ticket"] is not None:
            ActionTicket.from_record(value["ticket"])

    def save(self, phase, ticket, details):
        value = dict(version=1, phase=phase,
                     ticket=ticket.record() if ticket is not None else None, details=details)
        self._validate(value)
        current = self.read()
        boot.require(current is None or current["phase"] != "kernel-dispatch"
                     or (phase == "kernel-dispatch" and current["ticket"] == value["ticket"]),
                     "Unresolved kernel action cannot be replaced")
        self._write(value)

    def _write(self, value):
        self._validate(value)
        raw = json.dumps(value, allow_nan=False, sort_keys=True).encode()
        boot.require(len(raw) <= MAX_JOURNAL, "Recovery journal is oversized")
        self.path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
        parent = self.path.parent.stat()
        boot.require(parent.st_uid == self.owner_uid and not parent.st_mode & 0o022,
                     "Unsafe recovery journal directory")
        descriptor, temporary = tempfile.mkstemp(prefix=".operational-", dir=self.path.parent)
        try:
            with os.fdopen(descriptor, "wb") as target:
                os.fchmod(target.fileno(), 0o600)
                target.write(raw)
                target.flush()
                os.fsync(target.fileno())
            os.replace(temporary, self.path)
            directory = os.open(self.path.parent, os.O_RDONLY | os.O_CLOEXEC | os.O_DIRECTORY)
            try:
                os.fsync(directory)
            finally:
                os.close(directory)
        finally:
            Path(temporary).unlink(missing_ok=True)

    def arm(self, ticket):
        current = self.read()
        boot.require(current is None or current["phase"] != "kernel-dispatch",
                     "Unresolved previous kernel action")
        self.save("kernel-dispatch", ticket, current["details"] if current else {})

    def finish(self, ticket, *, joined):
        current = self.read()
        boot.require(current is not None and current["phase"] == "kernel-dispatch"
                     and current["ticket"] == ticket.record(), "Kernel action journal changed")
        boot.require(_identity() == (ticket.boot_id, ticket.kernel, ticket.controller),
                     "Kernel action owner changed before reconciliation")
        status = _status()
        outcome = classify(ticket, status, joined=joined)
        if not joined or outcome is Resolution.WAIT:
            return outcome
        if outcome is Resolution.UNAVAILABLE:
            # Preserve the very observation that caused refusal alongside
            # the admitted ticket. This snapshot never authorizes a write.
            current["details"]["kernel_failure"] = asdict(status)
        self._write(dict(current, phase="kernel-" + outcome.value))
        return outcome


def missed_window(details, generation):
    """Bind a closed provider to the failed generation before a reset or retry."""
    import services
    flow = details.get("flow")
    owners = details.get("owners")
    efs = "embedded-sdx55-efs-service.service"
    boot.require(type(flow) is dict and flow.get("phase") == "drain"
                 and flow.get("old_generation") == generation
                 and flow.get("generation") == generation + 1
                 and type(owners) is dict and set(owners) == {efs, provider.UNIT}
                 and not details.get("runtime_receipt") and not details.get("ready"),
                 "Runtime failure outside firmware startup")
    owner = provider.restore_owner(details.get("provider_owner"))
    receipt = owners[provider.UNIT]
    boot.require(owner.attempt.generation == generation
                 and owner.attempt.unit == services.unit(provider.UNIT, generation, flow.get("old_nonce"))
                 and asdict(owner.attempt) == details.get("provider_attempt")
                 and type(receipt) is dict and receipt.get("action") == "start"
                 and receipt.get("generation") == generation and receipt.get("unit") == owner.attempt.unit
                 and (receipt.get("invocation"), receipt.get("pid"), receipt.get("started_us"))
                     == (owner.invocation, owner.pid, owner.started_us),
                 "Runtime failure owner differs from admitted service")
    failure = provider.observe(owner)
    boot.require(type(failure) is provider.MissedModule
                 and asdict(failure) == details.get("missed_module")
                 and not services._job(owner.attempt.unit),
                 "Missing terminal runtime firmware evidence")
    return failure


def execute_child(lock_fd, action, generation, nonce, journal):
    firmware._lock(lock_fd)
    state = journal.read()
    boot.require(state is not None and state["phase"] == "kernel-dispatch",
                 "Missing durable kernel action admission")
    ticket = ActionTicket.from_record(state["ticket"])
    boot.require((ticket.action, ticket.expected_generation, ticket.nonce)
                 == (action, generation, nonce), "Stale kernel action child")
    boot.require(ticket.created_ns <= time.monotonic_ns() <= ticket.deadline_ns,
                 "Kernel action deadline is not current")
    boot.require(_identity() == (ticket.boot_id, ticket.kernel, ticket.controller),
                 "Kernel action owner changed")
    if ticket.reason == "runtime-missed":
        missed_window(state["details"], generation)
        boot.require(journal.read() == state, "Runtime recovery journal changed")
    _admissible(action, generation, ticket.reason, _status())
    _intent()
    boot.require(ticket.created_ns <= time.monotonic_ns() <= ticket.deadline_ns,
                 "Kernel action deadline is not current")
    try:
        write_action(boot.PCI, action, generation)
    except ActionReplyLost as error:
        raise boot.BootFailure("Kernel action reply lost; reconcile status") from error


def child(fd_text, action_text, generation_text, nonce):
    try:
        descriptor, generation = int(fd_text), int(generation_text)
        action = Action(action_text)
        valid = (str(descriptor) == fd_text and 0 <= descriptor < (1 << 31)
                 and str(generation) == generation_text
                 and type(nonce) is str and bool(re.fullmatch(r"[0-9a-f]{32}", nonce)))
        encode_action(action, generation)
    except (ValueError, TypeError):
        valid = False
    boot.require(valid, "Invalid action child arguments")
    boot.require(os.geteuid() == 0, "Kernel action requires root")
    execute_child(descriptor, action, generation, nonce,
                  ActionJournal(boot.STATE / "operational.json"))


class KernelWorker:
    """Nonblocking, inherited-owner worker; cancellation never certifies join."""

    def __init__(self, ticket, journal, lock_fd, *, popen=None):
        firmware._lock(lock_fd)
        self.ticket, self.cancelled = ticket, False
        journal.arm(ticket)  # Durable before the child can enter the kernel.
        self.process = (popen or subprocess.Popen)(
            [sys.executable, "-I", "-B", str(Path(boot.__file__).resolve()),
             "--operational-action-child", str(lock_fd), ticket.action.value,
             str(ticket.expected_generation), ticket.nonce],
            pass_fds=(lock_fd,), start_new_session=True,
            stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    @property
    def joined(self):
        return self.process.poll() is not None

    def cancel_expired(self):
        if not self.joined and not self.cancelled and time.monotonic_ns() >= self.ticket.deadline_ns:
            self.cancelled = True
            try:
                os.killpg(self.process.pid, signal.SIGKILL)
            except ProcessLookupError:
                pass
        return self.cancelled

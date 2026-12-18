"""Versioned metadata and single-write commands for the retained kernel owner.

This adapter grants no recovery/radio policy. The coordinator owns intent and
durable admission, and must reconcile kernel state after any uncertain reply.
Blocking action writes belong in its bounded, joined child, never its event loop.
"""

from dataclasses import dataclass, fields
from enum import Enum
import json
import os
from pathlib import Path
import select

MAX_STATUS_BYTES = 4096
U64_MAX = (1 << 64) - 1
PCI = Path("/sys/bus/pci/devices/0002:01:00.0")
PHASES = frozenset((
    "booting", "transport-ready", "quiescing", "resetting", "dma-fenced",
    "fresh-pbl", "old-retired", "starting", "start-failed", "unavailable", "unknown",
))
GENERATIONS = frozenset((
    "generation", "context_generation", "source_generation", "start_generation",
    "handoff_generation", "retired_generation", "joined_generation",
    "power_up_generation", "bhi_bytes",
))
RESULTS = frozenset(("result", "start_result", "abort_result"))


class ProtocolError(ValueError):
    pass


class ActionReplyLost(RuntimeError):
    """The one write has no complete reply; observe state before another action."""


@dataclass(frozen=True)
class _CommonStatus:
    version: int
    runtime: bool
    phase: str
    generation: int
    context_generation: int
    source_generation: int
    result: int


@dataclass(frozen=True)
class UnavailableStatus(_CommonStatus):
    pass


@dataclass(frozen=True)
class RuntimeStatus(_CommonStatus):
    start_generation: int
    start_result: int
    start_attempted: bool
    handoff_generation: int
    retired_generation: int
    joined_generation: int
    power_up_generation: int
    abort_result: int
    reset_attempted: bool
    effect_consumed: bool
    dma_fenced: bool
    old_retired: bool
    retirement_verified: bool
    blocked: bool
    requested: bool
    detached: bool
    initializing: bool
    core_registered: bool
    irqs_registered: bool
    irqs_enabled: bool
    bhi_retained: bool
    bhi_bytes: int
    pm_refs: int
    observer_ready: bool
    transport_ready: bool


def _unique_object(pairs):
    result = {}
    for key, value in pairs:
        if key in result:
            raise ProtocolError("Duplicate kernel status field")
        result[key] = value
    return result


def parse_status(raw):
    """Decode the current kernel ABI without promoting metadata to Serving."""
    if not isinstance(raw, bytes) or not raw or len(raw) > MAX_STATUS_BYTES:
        raise ProtocolError("Missing or oversized kernel status")
    try:
        payload = json.loads(raw.decode("ascii"), object_pairs_hook=_unique_object)
    except (UnicodeError, json.JSONDecodeError) as error:
        raise ProtocolError("Malformed kernel status") from error
    if not isinstance(payload, dict) or type(payload.get("runtime")) is not bool:
        raise ProtocolError("Missing kernel status tag")
    kind = RuntimeStatus if payload["runtime"] else UnavailableStatus
    schema = fields(kind)
    if set(payload) != {field.name for field in schema}:
        raise ProtocolError("Incomplete or unknown kernel status fields")
    for field in schema:
        value = payload[field.name]
        if type(value) is not field.type:
            raise ProtocolError("Incorrect kernel status field type")
        if field.name in GENERATIONS and not 0 <= value <= U64_MAX:
            raise ProtocolError("Kernel generation or byte count out of range")
        if field.name in RESULTS and not -(1 << 31) <= value < (1 << 31):
            raise ProtocolError("Kernel result out of range")
    if payload["version"] != 1 or payload["phase"] not in PHASES:
        raise ProtocolError("Unsupported kernel status version or phase")
    status = kind(**payload)
    if isinstance(status, UnavailableStatus):
        if status.phase != "unavailable" or any((status.generation,
                status.context_generation, status.source_generation)):
            raise ProtocolError("Inconsistent unavailable kernel owner")
        return status
    # runtime_init publishes its pointer only after both nonzero counters exist.
    if not status.generation or not status.context_generation or not 0 <= status.pm_refs <= 3:
        raise ProtocolError("Invalid runtime generation or retained PM count")
    ready = (
        status.phase == "transport-ready"
        and status.generation == status.context_generation == status.power_up_generation
        and not any((status.initializing, status.detached, status.blocked, status.requested))
        and status.core_registered and status.irqs_registered and status.irqs_enabled
    )
    if status.transport_ready and not ready:
        raise ProtocolError("Inconsistent Mission transport receipt")
    return status


class StatusFile:
    """Retain the event descriptor; seek/read acknowledges its observed event."""

    def __init__(self, device=PCI, *, wake_fd=None):
        self.wake_fd = wake_fd
        self.fd = os.open(Path(device) / "operational_recovery_status",
                          os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
        try:
            self.poll = select.poll()
            self.poll.register(self.fd, select.POLLPRI | select.POLLERR)
            if wake_fd is not None:
                self.poll.register(wake_fd, select.POLLIN)
        except BaseException:
            self.close()
            raise

    def __enter__(self):
        return self

    def __exit__(self, *_):
        self.close()

    def close(self):
        if self.fd is not None:
            descriptor, self.fd = self.fd, None
            os.close(descriptor)

    def read(self):
        if self.fd is None:
            raise ProtocolError("Kernel status descriptor is closed")
        os.lseek(self.fd, 0, os.SEEK_SET)
        return parse_status(os.read(self.fd, MAX_STATUS_BYTES + 1))

    def wait(self, timeout_ms):
        if type(timeout_ms) is not int or not 0 <= timeout_ms < (1 << 31):
            raise ValueError("Invalid kernel event timeout")
        if self.fd is None:
            raise ProtocolError("Kernel status descriptor is closed")
        events = self.poll.poll(timeout_ms)
        for descriptor, flags in events:
            if descriptor == self.wake_fd and flags == select.POLLIN:
                os.read(descriptor, 4096)
                continue
            if descriptor != self.fd or flags & (select.POLLHUP | select.POLLNVAL):
                raise ProtocolError("Kernel status owner disappeared")
        return any(flags & (select.POLLPRI | select.POLLERR) for _, flags in events)


class Action(Enum):
    START = "start"
    RECOVER = "recover"


def encode_action(action, generation):
    if not isinstance(action, Action) or type(generation) is not int or not 0 < generation <= U64_MAX:
        raise ValueError("Invalid typed kernel action or generation")
    return f"v1 {action.value} {generation}\n".encode("ascii")


def write_action(device, action, generation):
    """One effect-bearing write, with no buffering, flush, or retry on failure."""
    data = encode_action(action, generation)
    descriptor = os.open(Path(device) / "operational_recovery_control",
                         os.O_WRONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        if os.write(descriptor, data) != len(data):
            raise ActionReplyLost("Incomplete kernel reply; reconcile status")
    finally:
        os.close(descriptor)

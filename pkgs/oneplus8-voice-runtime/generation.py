"""Read current modem/publication identity; never command recovery or firmware."""

from contextlib import contextmanager
from dataclasses import dataclass, fields
import fcntl
import json
import math
import os
from pathlib import Path

PCI = Path("sys/bus/pci/devices/0002:01:00.0")
MAILBOX = Path("sys/module/oneplus8_voice_mailbox/parameters/publication")
U64_MAX = (1 << 64) - 1


def enabled(config):
    value = config.get("operational_modem", False)
    if type(value) is not bool or (not value and "modem" in config):
        raise RuntimeError("Invalid operational voice mode")
    return value


def _unique(pairs):
    value = {}
    for key, item in pairs:
        if key in value:
            raise RuntimeError("Duplicate mailbox publication field")
        value[key] = item
    return value


@dataclass(frozen=True)
class Publication:
    version: int
    generation_bound: bool
    attempt_generation: int
    generation: int
    sequence: int
    result: int
    submitted: bool
    invalidated: bool
    permanent_fault: bool


def parse_publication(raw):
    if type(raw) is not bytes or not raw or len(raw) > 4096:
        raise RuntimeError("Missing or oversized mailbox publication")
    try:
        value = json.loads(raw.decode("ascii"), object_pairs_hook=_unique)
    except (UnicodeError, ValueError) as error:
        raise RuntimeError("Malformed mailbox publication") from error
    schema = fields(Publication)
    if type(value) is not dict or set(value) != {f.name for f in schema}:
        raise RuntimeError("Invalid mailbox publication schema")
    if any(type(value[f.name]) is not f.type for f in schema):
        raise RuntimeError("Invalid mailbox publication types")
    if value["version"] != 1 or any(
        not 0 <= value[name] <= U64_MAX
        for name in ("attempt_generation", "generation", "sequence")
    ) or not -(1 << 31) <= value["result"] < (1 << 31):
        raise RuntimeError("Invalid mailbox publication range or version")
    return Publication(**value)


def _bounded(path):
    with path.open("rb") as source:
        return source.read(4097)


def current_status(root=Path("/")):
    # This is the same versioned decoder used by the firmware coordinator.
    from kernel_control import ProtocolError, RuntimeStatus, parse_status

    try:
        status = parse_status(_bounded(root / PCI / "operational_recovery_status"))
    except ProtocolError as error:
        raise RuntimeError("Invalid modem generation status") from error
    if not isinstance(status, RuntimeStatus) or not status.transport_ready or not (
        status.start_attempted and status.start_result == 0
        and status.start_generation == status.context_generation
    ):
        raise RuntimeError("Current modem generation is not Mission-ready")
    return status


def observe(root=Path("/")):
    before = current_status(root)
    publication = parse_publication(_bounded(root / MAILBOX))
    after = current_status(root)
    if not (
        before.context_generation == after.context_generation
        == publication.generation == publication.attempt_generation
        and publication.generation_bound and publication.submitted
        and publication.sequence > 0 and publication.result == 0
        and not publication.invalidated and not publication.permanent_fault
    ):
        raise RuntimeError("Mailbox publication does not match current modem generation")
    return dict(version=1, generation=after.context_generation,
                mailbox_sequence=publication.sequence)


def validate_identity(value):
    if type(value) is not dict or set(value) != {"version", "generation", "mailbox_sequence"}:
        raise RuntimeError("Invalid qualified modem identity")
    if type(value["version"]) is not int or value["version"] != 1 or any(
        type(value[key]) is not int or not 0 < value[key] <= U64_MAX
        for key in ("generation", "mailbox_sequence")
    ):
        raise RuntimeError("Invalid qualified modem identity")
    return value


def require_owner(config, root=Path("/")):
    if enabled(config):
        if observe(root) != validate_identity(config.get("modem")):
            raise RuntimeError("Qualified modem generation or publication changed")


def require_retired_route(previous, config, root=Path("/")):
    if not (enabled(config) and type(previous) is dict
            and previous.get("boot") == config["boot"]
            and previous.get("dirty") is True and previous.get("clean") is False):
        raise RuntimeError("Previous route is not a qualified same-boot dirty owner")
    old = validate_identity(previous.get("modem"))
    current = validate_identity(config.get("modem"))
    require_owner(config, root)
    status = current_status(root)
    if not (
        status.context_generation == current["generation"] > old["generation"]
        and status.source_generation == status.retired_generation >= old["generation"]
        and status.dma_fenced and status.old_retired and status.retirement_verified
    ):
        raise RuntimeError("Kernel retirement does not cover the previous route generation")


@contextmanager
def retired_runtime(previous, root=Path("/")):
    old = validate_identity(previous.get("modem"))
    status = current_status(root)
    if not (status.context_generation > old["generation"]
            and status.source_generation == status.retired_generation
            >= old["generation"] and status.dma_fenced and status.old_retired
            and status.retirement_verified):
        raise RuntimeError("Kernel retirement does not cover the previous voice generation")
    run = root / "run/oneplus8-voice-runtime"
    try:
        descriptor = os.open(run / "lock", os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    except OSError as error:
        raise RuntimeError("Previous voice runtime teardown is not proven") from error
    try:
        try:
            fcntl.flock(descriptor, fcntl.LOCK_EX | fcntl.LOCK_NB)
            state = json.loads((run / "state.json").read_text())
        except (OSError, ValueError) as error:
            raise RuntimeError("Previous voice runtime teardown is not proven") from error
        try:
            validate_identity(state.get("modem") if type(state) is dict else None)
        except RuntimeError as error:
            raise RuntimeError("Previous voice runtime teardown is not proven") from error
        if not (type(state) is dict and state.get("boot") == previous["boot"]
                and state.get("modem") == old
                and state.get("phase") in ("stopped", "failed")
                and state.get("children_joined") is True
                and state.get("calibration_balanced") is True
                and type(state.get("finished")) in (int, float)
                and math.isfinite(state["finished"]) and state["finished"] > 0
                and not (root / "sys/module/oneplus8_voice_calibration").exists()):
            raise RuntimeError("Previous voice runtime teardown is not proven")
        yield
    finally:
        os.close(descriptor)

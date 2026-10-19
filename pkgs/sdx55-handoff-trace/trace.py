"""Bounded MHI state and board-signal observation; no reset or data capture."""

import argparse
import json
import os
from pathlib import Path
import re
import select
import signal
import socket
import time

TRACE = Path("/sys/kernel/tracing")
PCI = Path("/sys/bus/pci/devices/0002:01:00.0")
EVENTS = ("mhi_intvec_states", "mhi_pm_st_transition", "mhi_ctrl_event")
PINS = {1: "modem_error", 3: "modem_status", 56: "host_status", 57: "host_error"}
STATE = r"(?:[A-Z][A-Z0-9_ ()]*|0x[0-9a-fA-F]+)"


def board_signals(text):
    marker = "parent: platform/f100000.pinctrl, f100000.pinctrl:"
    body = text.split(marker, 1)[1].split("gpiochip", 1)[0]
    values = {}
    for pin, name in PINS.items():
        match = re.search(rf"^ gpio{pin}\s+: (in|out)\s+(high|low)\s", body, re.M)
        if not match:
            raise ValueError(f"Missing board signal {name}")
        values[name] = match[2] == "high"
    return values


def parse_event(line, controller):
    # Retain state metadata only, never raw trace lines, addresses or payloads.
    match = re.search(
        r"\s(\d+\.\d+): (mhi_intvec_states|mhi_pm_st_transition|mhi_ctrl_event): "
        + re.escape(controller)
        + r": (.*)",
        line,
    )
    if not match:
        return None
    timestamp, event, body = match.groups()
    fields = {"event": event, "kernel_monotonic": float(timestamp)}
    if event == "mhi_intvec_states":
        parsed = re.fullmatch(
            rf"Local EE: ({STATE}) State: ({STATE}) Device EE: ({STATE}) Dev State: ({STATE})",
            body,
        )
        if not parsed:
            raise ValueError("Unrecognized MHI execution-environment trace")
        fields.update(
            zip(("local_ee", "state", "device_ee", "device_state"), parsed.groups())
        )
    elif event == "mhi_pm_st_transition":
        parsed = re.fullmatch(rf"Handling state transition: ({STATE})", body)
        if not parsed:
            raise ValueError("Unrecognized MHI transition trace")
        fields["transition"] = parsed[1]
    else:
        parsed = re.search(
            rf"DWORD0: 0x([0-9a-fA-F]{{8}}) DWORD1: 0x([0-9a-fA-F]{{8}}) State: ({STATE})$",
            body,
        )
        if not parsed:
            raise ValueError("Unrecognized MHI control trace")
        # An EE event carries its environment in DWORD0; other control events
        # carry channel completion metadata, not transferred buffer contents.
        fields.update(
            dword0=int(parsed[1], 16), dword1=int(parsed[2], 16), state=parsed[3]
        )
    return fields


def observe(instance, seconds, emit, stopped, ready, gpio_path, controller):
    descriptor = None
    try:
        board_signals(gpio_path.read_text())
        (instance / "tracing_on").write_text("0")
        (instance / "trace_clock").write_text("mono")
        (instance / "buffer_size_kb").write_text("64")
        for event in EVENTS:
            directory = instance / "events/mhi_host" / event
            (directory / "filter").write_text(f'name == "{controller}"')
            (directory / "enable").write_text("1")
        descriptor = os.open(
            instance / "trace_pipe", os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC
        )
        poll = select.poll()
        poll.register(descriptor, select.POLLIN)
        (instance / "tracing_on").write_text("1")
        ready()
        deadline = time.monotonic() + seconds
        pending = b""
        previous = None
        heartbeat = 0
        next_sample = 0
        while not stopped() and time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_sample:
                pins = board_signals(gpio_path.read_text())
                if pins != previous or now >= heartbeat:
                    emit({"event": "board_signals", "monotonic": now, **pins})
                    previous, heartbeat = pins, now + 5
                next_sample = now + 0.1
            if poll.poll(100):
                try:
                    chunk = os.read(descriptor, 65536)
                except BlockingIOError:
                    continue
                if not chunk:
                    raise RuntimeError("Trace stream ended")
                pending += chunk
                if len(pending) > 131072:
                    raise RuntimeError("Unterminated trace record")
                lines = pending.split(b"\n")
                pending = lines.pop()
                for line in lines:
                    text = line.decode("ascii", errors="replace")
                    if "LOST" in text and "EVENTS" in text:
                        emit({"event": "trace_loss"})
                    event = parse_event(text, controller)
                    if event:
                        emit(event)
        emit({"event": "observation_complete", "interrupted": stopped()})
    finally:
        if descriptor is not None:
            os.close(descriptor)
        # The caller owns an exclusively created instance, never global tracing.
        (instance / "tracing_on").write_text("0")
        for event in EVENTS:
            enable = instance / "events/mhi_host" / event / "enable"
            if enable.exists():
                enable.write_text("0")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=300)
    args = parser.parse_args()
    if not 1 <= args.seconds <= 1800:
        parser.error("Observation must last between 1 and 1800 seconds")
    for field, expected in (
        ("vendor", "0x17cb"),
        ("device", "0x0306"),
        ("subsystem_vendor", "0x17cb"),
        ("subsystem_device", "0x010c"),
    ):
        if (PCI / field).read_text().strip() != expected:
            raise RuntimeError("Unexpected PCI endpoint")
    controllers = [p.name for p in PCI.iterdir() if re.fullmatch(r"mhi\d+", p.name)]
    if len(controllers) != 1:
        raise RuntimeError("Expected one embedded MHI controller")
    controller = controllers[0]
    stop = False

    def interrupted(signum, frame):
        nonlocal stop
        stop = True

    for signum in (signal.SIGTERM, signal.SIGINT):
        signal.signal(signum, interrupted)

    def emit(item):
        print(json.dumps(item), flush=True)

    def ready():
        emit(
            {
                "event": "ready",
                "controller": controller,
                "boot": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
                "monotonic": time.monotonic(),
            }
        )
        address = os.environ.get("NOTIFY_SOCKET")
        if address:
            if address.startswith("@"):
                address = "\0" + address[1:]
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
                sock.connect(address)
                sock.sendall(b"READY=1\nSTATUS=Recording modem handoff states")

    # PID-qualified instances never replace another recorder's state.
    instance = TRACE / "instances" / f"sdx55-handoff-{os.getpid()}"
    instance.mkdir()
    emit({"event": "instance_created", "name": instance.name})
    try:
        observe(
            instance,
            args.seconds,
            emit,
            lambda: stop,
            ready,
            Path("/sys/kernel/debug/gpio"),
            controller,
        )
    finally:
        instance.rmdir()


if __name__ == "__main__":
    main()

"""Bounded MHI state and board-signal observation; no reset or data capture."""

import argparse
import errno
import json
import os
from pathlib import Path
import re
import select
import signal
import socket
import time

import kernel_log as kmsg
TRACE = Path("/sys/kernel/tracing")
PCI = Path("/sys/bus/pci/devices/0002:01:00.0")
EVENTS = ("mhi_intvec_states", "mhi_pm_st_transition", "mhi_ctrl_event")
PINS = {1: "modem_error", 3: "modem_status", 56: "host_status", 57: "host_error"}
STATE = r"(?:[A-Z][A-Z0-9_ ()]*|0x[0-9a-fA-F]+)"
RECOVERY_FUNCTIONS = frozenset({
    "mhi_recovery_request_generation", "mhi_recovery_irq_quiesce",
    "mhi_recovery_publish_dma", "mhi_pci_recovery_run_mode",
    "mhi_pci_recovery_before_effect", "mhi_pci_recovery_start",
    "qcom_pcie_recovery_begin",
})


def validate_boot(expected, current):
    if (not re.fullmatch(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", expected)
            or current != expected):
        raise RuntimeError("Expected boot is no longer running")


def capture_functions(available, *, recovery):
    names = {line.split()[0] for line in available.splitlines() if line.split()}
    required = {"devkmsg_read"} | (RECOVERY_FUNCTIONS if recovery else set())
    if not required <= names:
        raise RuntimeError("Required recovery functions are not traceable")
    chosen = set(required)
    if recovery:
        chosen.update(name for name in names if name.startswith((
            "mhi_pci_recovery_", "qcom_pcie_recovery_")))
        # Existing function entries add no PCI/MMIO reads. These boundaries
        # share trace_clock=mono with the reset owner; kmsg uses another clock.
        controller_boundaries = {
            "qcom_pcie_link_up", "qcom_pcie_retained_gate_config",
            "qcom_pcie_retained_cycle", "__qcom_pcie_retained_diagnostic",
            "instantnoodle_sdx55_reset_get", "instantnoodle_sdx55_reset_apply",
            "instantnoodle_sdx55_reset_put", "instantnoodle_sdx55_reset_sequence",
            "instantnoodle_sdx55_warm_reset",
        }
        chosen.update(name for name in names
                      if name.split(".", 1)[0] in controller_boundaries)
        if "msleep" in names:
            chosen.add("msleep")
    return tuple(sorted(chosen))


def parse_function_event(line, functions):
    # Function tracing is filtered in an exclusively owned instance. Discard
    # the task name, CPU and raw trace line, retaining only the call boundary.
    match = re.search(
        r"-(\d+)\s+\[\d+\]\s+\S+\s+(\d+\.\d+): "
        r"([A-Za-z_][A-Za-z0-9_.]*) <-\s*([A-Za-z_][A-Za-z0-9_.]*)"
        r"(?: \[[A-Za-z0-9_-]+\])?\s*$", line)
    if not match or match[3] not in functions:
        return None
    pid, timestamp, function, caller = match.groups()
    # msleep supplies a boundary after the owner's inline reset write. Its
    # unrelated callers are never retained.
    if function == "msleep":
        pmic_caller = caller.split(".", 1)[0] in {
            "instantnoodle_sdx55_reset_sequence", "instantnoodle_sdx55_reset_apply"}
        if not pmic_caller and not caller.startswith((
                "mhi_pci_recovery_", "qcom_pcie_recovery_")):
            return None
    return {"event": "recovery_function", "kernel_monotonic": float(timestamp),
            "pid": int(pid), "function": function, "caller": caller}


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


def observe(instance, seconds, emit, stopped, ready, gpio_path, controller,
            functions=(), kernel_log=False):
    descriptor = None
    kernel_descriptor = None

    def kernel_record():
        try:
            raw = os.read(kernel_descriptor, 8192)
        except BlockingIOError:
            return
        except OSError as error:
            if error.errno == errno.EPIPE:
                emit({"event": "trace_loss", "source": "kernel_log"})
                raise RuntimeError("Kernel log overrun") from error
            raise
        if not raw:
            raise RuntimeError("Kernel log stream ended")
        item = kmsg.parse_record(raw)
        if item:
            emit(item)

    try:
        board_signals(gpio_path.read_text())
        (instance / "tracing_on").write_text("0")
        (instance / "trace_clock").write_text("mono")
        (instance / "buffer_size_kb").write_text("64")
        for event in EVENTS:
            directory = instance / "events/mhi_host" / event
            (directory / "filter").write_text(f'name == "{controller}"')
            (directory / "enable").write_text("1")
        if functions:
            (instance / "set_ftrace_filter").write_text("\n".join(functions))
            (instance / "current_tracer").write_text("function")
        descriptor = os.open(
            instance / "trace_pipe", os.O_RDONLY | os.O_NONBLOCK | os.O_CLOEXEC
        )
        poll = select.poll()
        poll.register(descriptor, select.POLLIN)
        if kernel_log:
            kernel_descriptor = kmsg.open_reader()
            poll.register(kernel_descriptor, select.POLLIN)
        (instance / "tracing_on").write_text("1")
        if kernel_log:
            # This read produces an independently visible devkmsg_read entry.
            kernel_record()
        if kernel_log:
            # Preserve the raw timestamp fields for existing readers, but never
            # imply cross-source ordering without an actual calibration.
            emit({"event": "clock_sources", "trace_clock": "mono",
                  "kernel_log_clock": "local_clock", "synchronized": False})
        ready()
        deadline = time.monotonic() + seconds
        pending = b""
        previous = None
        heartbeat = 0
        next_sample = 0
        verified = False
        while not stopped() and time.monotonic() < deadline:
            now = time.monotonic()
            if now >= next_sample:
                pins = board_signals(gpio_path.read_text())
                if pins != previous or now >= heartbeat:
                    emit({"event": "board_signals", "monotonic": now, **pins})
                    previous, heartbeat = pins, now + 5
                next_sample = now + 0.1
            for readable, flags in poll.poll(100):
                if readable == kernel_descriptor:
                    kernel_record()
                    continue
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
                    if event is None and functions:
                        event = parse_function_event(text, functions)
                    if event:
                        emit(event)
                        if (not verified and kernel_log
                                and event.get("function") == "devkmsg_read"
                                and event.get("pid") == os.getpid()):
                            verified = True
                            emit({"event": "capture_verified", "pid": os.getpid()})
    finally:
        # The caller owns an exclusively created instance, never global tracing.
        try:
            (instance / "tracing_on").write_text("0")
        finally:
            # tracefs pins the current tracer through the open trace iterator.
            # Closing it must precede changing current_tracer (otherwise EBUSY).
            try:
                if descriptor is not None:
                    os.close(descriptor)
            finally:
                if kernel_descriptor is not None:
                    os.close(kernel_descriptor)
            if functions:
                (instance / "current_tracer").write_text("nop")
                (instance / "set_ftrace_filter").write_text("")
            for event in EVENTS:
                enable = instance / "events/mhi_host" / event / "enable"
                if enable.exists():
                    enable.write_text("0")
    emit({"event": "observation_complete", "interrupted": stopped()})


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--seconds", type=int, default=300)
    parser.add_argument("--expected-boot")
    parser.add_argument("--kernel-log", action="store_true")
    parser.add_argument("--recovery-functions", action="store_true")
    args = parser.parse_args()
    if not 1 <= args.seconds <= 1800:
        parser.error("Observation must last between 1 and 1800 seconds")
    args.kernel_log = args.kernel_log or args.recovery_functions
    if args.kernel_log and not args.expected_boot:
        parser.error("Recovery capture requires --expected-boot")
    if args.expected_boot:
        validate_boot(args.expected_boot, Path("/proc/sys/kernel/random/boot_id").read_text().strip())
    functions = capture_functions((TRACE / "available_filter_functions").read_text(),
                                  recovery=args.recovery_functions) if args.kernel_log else ()
    if args.kernel_log:
        # A stalled USB consumer must cause cleanup, never hold this process
        # forever in a blocking telemetry write beyond the observation limit.
        os.set_blocking(1, False)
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
        if args.kernel_log:
            raw = (json.dumps(item) + "\n").encode()
            if os.write(1, raw) != len(raw):
                raise RuntimeError("Telemetry write was incomplete")
        else:
            print(json.dumps(item), flush=True)

    def ready():
        emit(
            {
                "event": "ready",
                "controller": controller,
                "boot": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
                "monotonic": time.monotonic(),
                "pid": os.getpid(),
                "functions": functions,
                "kernel_log": args.kernel_log,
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
            functions=functions,
            kernel_log=args.kernel_log,
        )
    finally:
        instance.rmdir()
    if args.kernel_log:
        emit({"event": "instance_removed", "name": instance.name})


if __name__ == "__main__":
    main()

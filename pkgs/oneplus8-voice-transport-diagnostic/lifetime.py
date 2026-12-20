"""Continuous, current-boot transport guards; never invent remote readiness."""

import hashlib
import json
import os
import select
import stat
import struct
import subprocess
import time
from pathlib import Path

CTRL = 0xFFFFFFFE
SERVICES = {(66, 1 | (74 << 8)): (5, 3), (4101, 2): (5, None), (9, 2): (3, None)}


def check_qualification(path, boot, root=Path("/")):
    """Require the runtime's current boot/AudioPD owner before advertising.

    The owner already validates every voice module and queries real AudioPD
    readiness. Relays independently check the privileged QRTR implementation
    and mailbox instead of depending on receipts from manual diagnostics.
    """
    if path is None:
        raise RuntimeError("Continuous transport requires boot qualification")
    with path.open() as source:
        mode = os.fstat(source.fileno())
        if mode.st_uid or not stat.S_ISREG(mode.st_mode) or mode.st_mode & 0o022:
            raise RuntimeError("Unsafe voice qualification file")
        config = json.load(source)
    if (
        config["boot"] != boot
        or boot != (root / "proc/sys/kernel/random/boot_id").read_text().strip()
    ):
        raise RuntimeError("Voice qualification is from another boot")
    if config["kernel"] != str((root / "run/booted-system/kernel").resolve().parent):
        raise RuntimeError("Qualified voice kernel changed")
    note = root / "sys/module/qrtr/notes/.note.gnu.build-id"
    if hashlib.sha256(note.read_bytes()).hexdigest() != config["modules"]["qrtr"]:
        raise RuntimeError("Qualified QRTR implementation changed")
    argv = [
        "systemctl",
        "show",
        "oneplus8-audio-pd.service",
        "-p",
        "MainPID",
        "-p",
        "InvocationID",
    ]
    try:
        output = subprocess.check_output(argv, text=True, timeout=5)
    except subprocess.TimeoutExpired:
        # The first child has been reaped. Require a fresh owner reply
        # before advertising either transport, even on this final attempt.
        output = subprocess.check_output(argv, text=True, timeout=2)
    properties = dict(line.split("=", 1) for line in output.splitlines())
    owner = {"pid": properties["MainPID"], "invocation": properties["InvocationID"]}
    if owner["pid"] == "0" or not owner["invocation"] or owner != config["audio_pd"]:
        raise RuntimeError("Qualified AudioPD owner changed")
    check_mailbox(root / "sys/module")


class StatusWriter:
    def __init__(self, path, state, interval):
        self.path, self.state, self.interval = path, state, interval
        self.last = float("-inf")
        self.dirty = False

    def changed(self, force=False):
        self.dirty = True
        self.flush(force)

    def flush(self, force=False):
        now = time.monotonic()
        if not self.dirty or (not force and now - self.last < self.interval):
            return
        temporary = self.path.with_suffix(".new")
        fd = os.open(
            temporary, os.O_WRONLY | os.O_CREAT | os.O_TRUNC | os.O_NOFOLLOW, 0o600
        )
        with os.fdopen(fd, "w") as target:
            target.write(json.dumps(self.state, indent=2) + "\n")
        temporary.replace(self.path)
        self.last, self.dirty = now, False


class EndpointState:
    def __init__(self):
        self.present = {}

    def receive(self, peer, raw):
        if peer != (1, CTRL):
            return
        if len(raw) != 20:
            raise RuntimeError("Invalid service discovery packet")
        kind, service, instance, node, port = struct.unpack("<IIIII", raw)
        key = (service, instance)
        if kind not in (4, 5) or key not in SERVICES:
            return
        address = (node, port)
        expected = SERVICES[key]
        if (
            node != expected[0]
            or not 0 < port < CTRL
            or (expected[1] is not None and port != expected[1])
        ):
            raise RuntimeError("Voice endpoint changed")
        if kind == 5:
            raise RuntimeError("Voice endpoint withdrawn; recovery required")
        if key in self.present and self.present[key] != address:
            raise RuntimeError("Voice endpoint replaced")
        self.present[key] = address

    @property
    def ready(self):
        return self.present.keys() == SERVICES.keys()


class EndpointWatch:
    def __init__(self, factory, send, receive):
        self.conn = factory()
        self.receive = receive
        self.send = send
        self.state = EndpointState()
        self.registered = []
        try:
            for service, instance in SERVICES:
                send(
                    self.conn,
                    (1, CTRL),
                    struct.pack("<IIIII", 10, service, instance, 0, 0),
                )
                self.registered.append((service, instance))
            deadline = time.monotonic() + 5
            while not self.state.ready:
                if time.monotonic() >= deadline:
                    raise RuntimeError("Voice endpoint discovery timed out")
                self.poll(0.1)
        except BaseException:
            self.close()
            raise

    def poll(self, timeout=0):
        # Bound work so packet traffic cannot starve stop/health handling.
        for _ in range(64):
            if not select.select([self.conn.fd], [], [], timeout)[0]:
                return
            self.state.receive(*self.receive(self.conn))
            timeout = 0

    def close(self):
        try:
            for service, instance in self.registered:
                try:
                    self.send(
                        self.conn,
                        (1, CTRL),
                        struct.pack("<IIIII", 11, service, instance, 0, 0),
                    )
                except OSError:
                    pass
        finally:
            self.conn.close()


def check_mailbox(root=Path("/sys/module")):
    mailbox = root / "oneplus8_voice_mailbox/parameters"
    if (mailbox / "result").read_text().strip() != "0" or (
        mailbox / "invalidated"
    ).read_text().strip() != "N":
        raise RuntimeError("Voice mailbox unavailable; recovery required")
    calibration = root / "oneplus8_voice_calibration/parameters/invalidated"
    if calibration.exists() and calibration.read_text().strip() != "N":
        raise RuntimeError("Voice calibration invalidated; recovery required")


def event(result, values, limit):
    result["event_count"] = result.get("event_count", 0) + 1
    result["events"].append({"time": time.time(), **values})
    del result["events"][:-limit]


def pending_expired(timestamps, now):
    return any(now - started >= 5 for started in timestamps.values())

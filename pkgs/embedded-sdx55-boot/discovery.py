"""Observe QRTR before the first radio command for this modem generation."""

from dataclasses import dataclass
import os
from pathlib import Path
import re
import subprocess

import boot

# Node 2 is the SDX55 router. Node 3 hosts WDS, DMS and NAS. Service ports
# can change between boots. A list of ten unrelated services is insufficient.
REQUIRED = {1, 2, 3}
EARLY = {(66, 1, 165), (15, 1, 0), (21, 1, 0), (24, 1, 100), (22, 1, 32),
         (23, 1, 100), (36, 1, 0), (49, 1, 2), (17, 1, 0), (34, 1, 0)}


@dataclass(frozen=True)
class Directory:
    ports: int
    router: bool
    entries: frozenset

    @property
    def services(self):
        return {entry[0] for entry in self.entries}

    def partial_startup(self):
        return self.router and self.ports == len(EARLY) and self.entries == EARLY


def parse(text):
    lines = text.splitlines()
    if not lines or lines[0].split() != ["Service", "Version", "Instance", "Node", "Port"]:
        return None
    ports, entries, required = set(), set(), set()
    router = False
    for line in lines[1:]:
        row = line.split(maxsplit=5)
        if len(row) < 5 or any(not re.fullmatch(r"[0-9]{1,10}", row[i]) for i in (0, 2, 3, 4)):
            return None
        service, node, port = (int(row[i]) for i in (0, 3, 4))
        if row[1] != "N/A" and not re.fullmatch(r"[0-9]{1,3}", row[1]):
            return None
        if not 0 < port < 2**32 - 1 or int(row[2]) >= 2**32:
            return None
        if node == 2 and service == 15 and row[1:3] == ["1", "0"]:
            router = True
        if node != 3:
            continue
        if not 0 < service < 2**32 or port in ports:
            return None
        if service in REQUIRED and (service in required or row[1:3] != ["1", "0"]):
            return None
        ports.add(port)
        if service in REQUIRED:
            required.add(service)
        entries.add((service, int(row[1]) if row[1] != "N/A" else None, int(row[2])))
    return Directory(len(ports), router, frozenset(entries))


def observe():
    try:
        return parse(boot.read_command(["qrtr-lookup"]))
    except boot.UnjoinedChildError:
        raise
    except (boot.BootFailure, OSError, ValueError):
        return None


def mode_readable():
    try:
        code, reply = boot.command(["qmicli", "-d", "qrtr://3", "--dms-get-operating-mode"],
                                   10, capture=True, quiet_stderr=True)
    except (subprocess.TimeoutExpired, OSError, ValueError):
        return False
    modes = [line.strip() for line in reply.splitlines() if line.strip().startswith("Mode:")]
    return code == 0 and len(modes) == 1 and modes[0] in {
        "Mode: 'online'", "Mode: 'offline'", "Mode: 'low-power'", "Mode: 'shutting-down'",
        "Mode: 'persistent-low-power'", "Mode: 'mode-only-low-power'",
    }


def request(flow):
    """One sysfs write. A short write or lost reply never permits resubmission."""
    controller = Path(flow.controller)
    channel = controller / (controller.name + "_IPCR")
    boot.require(channel.resolve(strict=True) == channel, "Unexpected IPCR channel")
    data = f"{flow.generation}\n".encode()
    fd = os.open(channel / "rediscover", os.O_WRONLY | os.O_CLOEXEC | os.O_NOFOLLOW)
    try:
        return os.write(fd, data) == len(data)
    finally:
        os.close(fd)

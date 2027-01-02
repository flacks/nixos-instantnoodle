"""Temporarily gate the embedded SDX55 MHI controller for one system sleep."""

import fcntl
import os
from pathlib import Path
import re
import stat
import sys
import tempfile
import time

RUN = Path("/run/oneplus8-modem-wake")
SYS = Path("/sys")
PCI = "0002:01:00.0"
TOPOLOGY = f"devices/platform/soc@0/1c10000.pcie/pci0002:00/0002:00:00.0/{PCI}"
IDS = {"vendor": "0x17cb", "device": "0x0306", "subsystem_vendor": "0x17cb", "subsystem_device": "0x010c"}
ON, OFF = b"enabled\n", b"disabled\n"


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def controller():
    parent = SYS / TOPOLOGY
    require((SYS / "bus/pci/devices" / PCI).resolve(strict=True) == parent, "unexpected PCI topology")
    require((parent / "driver").resolve(strict=True) == SYS / "bus/pci/drivers/mhi-pci-generic", "PCI driver")
    for key, expected in IDS.items():
        require((parent / key).read_text().strip() == expected, "unexpected PCI identity")

    devices = [p for p in parent.iterdir() if re.fullmatch(r"mhi[0-9]+", p.name)]
    require(len(devices) == 1, "ambiguous MHI controller")
    dev = devices[0]
    require((SYS / "bus/mhi/devices" / dev.name).resolve(strict=True) == dev, "MHI parent")
    require((dev / "subsystem").resolve(strict=True) == SYS / "bus/mhi", "MHI bus")
    wake = dev / "power/wakeup"
    require(wake.resolve(strict=True) == wake, "redirected wake control")
    # The marker is only compared with the independently discovered controller.
    # Never interpret its contents as a path or reuse an index after a rebind.
    identity = ["v1", dev.name]
    for path in (parent, dev, wake):
        info = path.stat()
        identity.extend((str(info.st_dev), str(info.st_ino)))
    return wake, (" ".join(identity) + "\n").encode()


def state(path):
    with path.open("rb", buffering=0) as f:
        value = f.read(32)
    require(value in (ON, OFF), "invalid wake state")
    return value


def change(target, expected, desired, marker=None):
    path, identity = target
    # Pin the attribute before the final checks so a rebind cannot redirect IO.
    fd = os.open(path, os.O_WRONLY | os.O_NOFOLLOW)
    try:
        require(os.path.samestat(os.fstat(fd), path.stat()), "wake attribute replaced")
        require(controller() == target and state(path) == expected, "controller or policy changed")
        if marker is not None:
            mark(marker, identity)
        require(os.write(fd, desired) == len(desired), "short wake write")
    finally:
        os.close(fd)
    # Linux wakeup_store can report a full write even if registration failed.
    require(controller() == target and state(path) == desired, "wake readback failed")


def mark(marker, identity):
    # Publish ownership before the sysfs write, including if the unit is killed.
    with tempfile.NamedTemporaryFile(dir=RUN, delete=False) as f:
        try:
            f.write(identity)
            f.flush()
            os.link(f.name, marker)
        finally:
            os.unlink(f.name)


def restore(marker):
    try:
        info = marker.lstat()
    except FileNotFoundError:
        return False
    require(stat.S_ISREG(info.st_mode) and info.st_uid == os.geteuid()
            and stat.S_IMODE(info.st_mode) == 0o600 and info.st_size <= 256, "unsafe wake marker")
    saved = marker.read_bytes()
    for attempt in range(3):
        try:
            target = controller()
            path, identity = target
            require(saved == identity, "stale wake marker")
            if state(path) == OFF:
                change(target, OFF, ON)
            require(controller() == target and state(path) == ON, "failed to restore modem wake")
            marker.unlink()
            return True
        except (OSError, ValueError):
            if attempt == 2:
                raise
            time.sleep(0.05)


def run(args):
    require(args in (["prepare", "true"], ["prepare", "false"], ["restore"]), "invalid arguments")
    require(RUN.resolve(strict=True) == RUN, "redirected runtime directory")
    fd = os.open(RUN, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
    try:
        info = os.fstat(fd)
        require(info.st_uid == os.geteuid() and stat.S_IMODE(info.st_mode) == 0o700,
                "unsafe runtime directory")
        fcntl.flock(fd, fcntl.LOCK_EX)
        marker = RUN / "restore"
        previous = restore(marker)
        if args != ["prepare", "false"]:
            return
        require(not previous, "previous sleep did not restore modem wake")
        target = controller()
        if state(target[0]) == OFF:
            return  # Another owner disabled wake. Never enable it on their behalf.
        try:
            change(target, ON, OFF, marker)
        except BaseException:
            restore(marker)
            raise
    finally:
        os.close(fd)


if __name__ == "__main__":
    try:
        require(os.geteuid() == 0, "requires root")
        run(sys.argv[1:])
    except (OSError, ValueError, RuntimeError) as exc:
        sys.exit(f"SDX55 wake policy failed ({exc})")

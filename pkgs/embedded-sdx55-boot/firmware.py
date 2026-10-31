"""Generation-bound reuse of the ordinary signed-image loader.

No reset, radio enable, EFS write, provider restart or readiness shortcut lives
here. The recovery coordinator owns durable admission and service generations.
"""

from contextlib import ExitStack
from dataclasses import dataclass
import fcntl
import os
from pathlib import Path
import re
import stat
import sys

import boot
from kernel_control import RuntimeStatus, StatusFile, U64_MAX, Action, encode_action

BOARD = Path("/sys/firmware/devicetree/base/compatible")
BOOTED_KERNEL = Path("/run/booted-system/kernel")
FIRMWARE = "/etc/embedded-sdx55/firmware"
MANIFEST = "/etc/embedded-sdx55/image-manifest"


@dataclass(frozen=True)
class TransferFailure:
    generation: int
    exit_status: int


@dataclass(frozen=True)
class MissionReceipt:
    """One current transport observation; provider/voice/Serving are separate."""
    generation: int
    kernel: str
    controller: Path
    efs_inode: int
    ip_inode: int


def _lock(lock_fd):
    boot.require(type(lock_fd) is int and 0 <= lock_fd < (1 << 31),
                 "Invalid inherited ownership descriptor")
    inherited = os.fstat(lock_fd)
    owner = (boot.STATE / "owner.lock").stat(follow_symlinks=False)
    boot.require(stat.S_ISREG(owner.st_mode) and stat.S_ISREG(inherited.st_mode)
                 and (inherited.st_dev, inherited.st_ino) == (owner.st_dev, owner.st_ino),
                 "Missing inherited ownership lock")
    # The parent's inherited open description already owns this flock. A
    # separate opener cannot acquire it while the admitted owner is alive.
    fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)


def _owner():
    boot.require(b"oneplus,instantnoodle" in BOARD.read_bytes().split(b"\0"),
                 "Unexpected operational modem board")
    boot.require(BOOTED_KERNEL.resolve(strict=True).parent == Path(boot.KERNEL),
                 "Operational recovery requires the matching booted kernel")
    return boot.validate_device(reset_policy=None)


def _current(status, generation):
    boot.require(isinstance(status, RuntimeStatus) and status.runtime,
                 "Operational modem runtime is unavailable")
    boot.require(status.generation == status.context_generation == generation,
                 "Modem generation changed")
    boot.require(status.start_generation == status.power_up_generation == generation
                 and status.start_attempted and status.start_result == 0,
                 "Current startup has not been consumed")
    boot.require(not any((status.detached, status.initializing, status.blocked, status.requested))
                 and status.core_registered and status.irqs_registered and status.irqs_enabled,
                 "Current modem admission is closed")
    return status


def _loading(status, generation):
    _current(status, generation)
    boot.require(status.phase in ("booting", "starting") and not status.transport_ready,
                 "Modem is not awaiting its ordinary firmware transfer")


def _sahara_binding(controller, port):
    # mhi_wwan_ctrl passes its controller to wwan_create_port(). WWAN core
    # groups the character port separately from the logical MHI channel.
    resolved = port.resolve(strict=True)
    group = resolved.parent
    boot.require(group.parent == controller / "wwan"
                 and re.fullmatch(r"wwan[0-9]+", group.name)
                 and (group / "device").resolve(strict=True) == controller,
                 "Wrong ordinary Sahara WWAN parent")
    boot.require((resolved / "type").read_bytes() == b"FIREHOSE\n",
                 "Wrong ordinary Sahara port type")
    ports = [path for path in group.iterdir()
             if path.is_dir() and (path / "type").is_file()
             and (path / "type").read_bytes() == b"FIREHOSE\n"]
    boot.require(ports == [resolved], "Ambiguous ordinary Sahara port")
    channel = controller / (controller.name + "_FIREHOSE")
    boot.require(channel.is_dir() and channel.resolve(strict=True).parent == controller
                 and (channel / "driver").is_dir()
                 and (channel / "driver").resolve(strict=True).name == "mhi_wwan_ctrl",
                 "Wrong current MHI Sahara channel")
    return resolved, channel


def exec_transfer(lock_fd, generation):
    """Internal joined worker: validate, pin, recheck, then exec exactly once."""
    encode_action(Action.START, generation)  # Shared canonical u64 validation.
    _lock(lock_fd)
    controller = _owner()
    with StatusFile(boot.PCI) as source, ExitStack() as descriptors:
        def available():
            _loading(source.read(), generation)
            try:
                boot.transport(controller)
                return True
            except FileNotFoundError:
                return False

        boot.bounded_wait(available, 30, "Fresh ordinary Sahara channel did not appear")
        port, inode = boot.transport(controller)
        resolved, channel = _sahara_binding(controller, port)
        before = port.stat()
        channel_before = channel.stat()
        boot.require(before.st_ino == inode, "Sahara port changed before pin")
        channel_fd = os.open(channel, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW)
        descriptors.callback(os.close, channel_fd)
        channel_pinned = os.fstat(channel_fd)
        boot.require((channel_pinned.st_dev, channel_pinned.st_ino)
                     == (channel_before.st_dev, channel_before.st_ino),
                     "Sahara MHI channel changed during pin")
        directory = os.open(resolved, os.O_RDONLY | os.O_DIRECTORY | os.O_CLOEXEC | os.O_NOFOLLOW)
        descriptors.callback(os.close, directory)
        pinned = os.fstat(directory)
        boot.require((pinned.st_dev, pinned.st_ino) == (before.st_dev, before.st_ino),
                     "Sahara directory changed during pin")
        descriptor = os.open(boot.SAHARA, os.O_RDWR | os.O_CLOEXEC | os.O_NOCTTY)
        descriptors.callback(os.close, descriptor)
        device = os.fstat(descriptor)
        boot.require(stat.S_ISCHR(device.st_mode), "Sahara channel is not a character device")
        dev = os.open("dev", os.O_RDONLY | os.O_CLOEXEC | os.O_NOFOLLOW, dir_fd=directory)
        try:
            number = os.read(dev, 64)
        finally:
            os.close(dev)
        boot.require(number == f"{os.major(device.st_rdev)}:{os.minor(device.st_rdev)}\n".encode(),
                     "Opened Sahara channel does not match its pinned port")
        current, current_inode = boot.transport(controller)
        current_resolved, current_channel = _sahara_binding(controller, current)
        boot.require(current_resolved == resolved and current_inode == pinned.st_ino,
                     "Sahara port changed after open")
        current_child = current_channel.stat()
        boot.require((current_child.st_dev, current_child.st_ino)
                     == (channel_pinned.st_dev, channel_pinned.st_ino),
                     "Sahara MHI channel changed after open")
        boot.require(_owner() == controller, "MHI controller changed after open")
        _loading(source.read(), generation)
        # Metadata descriptors close on exec. Only the exact channel and the
        # transaction lock cross into the immutable existing loader. Kernel
        # child-generation admission still rejects late old-descriptor I/O.
        os.set_inheritable(descriptor, True)
        os.set_inheritable(lock_fd, True)
        os.execv(boot.LOADER, [boot.LOADER, "--transport-fd", str(descriptor), FIRMWARE, MANIFEST])
        raise boot.BootFailure("Ordinary loader exec unexpectedly returned")


def wait_mission(generation):
    encode_action(Action.START, generation)
    controller = _owner()
    receipt = None
    with StatusFile(boot.PCI) as source:
        def ready():
            nonlocal receipt
            status = _current(source.read(), generation)
            if not status.transport_ready:
                return False
            paths = [controller / (controller.name + suffix) for suffix in ("_EFS", "_IP_HW0")]
            try:
                identities = [path.stat().st_ino for path in paths]
                boot.require(all(path.resolve(strict=True).parent == controller for path in paths),
                             "Mission child belongs to another controller")
            except FileNotFoundError:
                return False
            after = _current(source.read(), generation)
            if not after.transport_ready:
                return False
            boot.require(_owner() == controller, "Mission controller changed")
            receipt = MissionReceipt(generation, boot.KERNEL, controller, *identities)
            return True

        boot.bounded_wait(ready, 20, "No current-generation Mission and runtime children")
    return receipt


def transfer(lock_fd, generation):
    """One bounded worker. Its failure never becomes a reset or implicit retry."""
    encode_action(Action.START, generation)
    _lock(lock_fd)
    _owner()
    with StatusFile(boot.PCI) as source:
        status = _current(source.read(), generation)
        if status.transport_ready:
            # Lost successful replies reconcile to live Mission, without
            # serving the same images to an already running modem again.
            return wait_mission(generation)
        _loading(status, generation)
    result, _ = boot.command([
        sys.executable, "-I", "-B", str(Path(boot.__file__).resolve()),
        "--operational-transfer-child", str(lock_fd), str(generation),
    ], 90, pass_fds=(lock_fd,))
    if result:
        return TransferFailure(generation, result)
    return wait_mission(generation)


def child(lock_text, generation_text):
    try:
        lock_fd, generation = int(lock_text), int(generation_text)
        valid = (str(lock_fd) == lock_text and str(generation) == generation_text
                 and 0 <= lock_fd < (1 << 31) and 0 < generation <= U64_MAX)
    except ValueError:
        valid = False
    boot.require(valid, "Invalid transfer child arguments")
    exec_transfer(lock_fd, generation)

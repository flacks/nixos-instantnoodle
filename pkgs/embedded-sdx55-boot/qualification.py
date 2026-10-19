"""Controlled startup qualification; never emulate a debug loader result.

This helper is packaged only for a separate diagnostic boot configuration.
It uses the boot owner's unchanged RC2 recovery and readiness implementation.
"""

import configparser
import fcntl
import importlib.util
import json
import os
import select
import socket
import stat
import struct
import subprocess
import sys
from pathlib import Path

SUPERVISOR = "@supervisor@/share/embedded-sdx55-boot/boot.py"
ADMISSION = Path("/var/lib/embedded-sdx55-qualification")
DEBUG_ADMISSION = Path("/var/lib/embedded-sdx55-debug-qualification")


def consume_file(path):
    """Publish consumption without replacing an earlier attempt, then disarm."""
    os.link(path, path.with_name("consumed.json"))
    fd = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
        path.unlink()
        os.fsync(fd)
    finally:
        os.close(fd)


def take_admission(core, request_debug=False):
    directory = DEBUG_ADMISSION if request_debug else ADMISSION
    path = directory / "armed.json"
    if not path.exists():
        return False
    for node, mode in ((directory, 0o700), (path, 0o600)):
        info = node.stat()
        core.require(
            not node.is_symlink()
            and info.st_uid == 0
            and stat.S_IMODE(info.st_mode) == mode,
            "Qualification admission is not privately owned by root",
        )
    core.require(path.is_file(), "Qualification admission is not a regular file")
    value = json.loads(path.read_text())
    core.require(
        value["version"] == 1
        and value["classification"]
        == ("controlled debug request" if request_debug else "controlled held startup")
        and value["kernel"] == core.KERNEL
        and value["prior_boot"]
        != Path("/proc/sys/kernel/random/boot_id").read_text().strip()
        and value["system"] == str(Path("/run/current-system").resolve())
        and value["system"] == str(Path("/run/booted-system").resolve())
        and value["system"] == str(Path("/nix/var/nix/profiles/system").resolve()),
        "Qualification boot or generation does not match admission",
    )
    consume_file(path)
    return True


def wait_inhibitor(core):
    """Require the live test owner to hold logind's blocking sleep lease."""
    host = socket.gethostname()

    def ready():
        fields = dict(
            line.split("=", 1)
            for line in core.read_command(
                [
                    "systemctl",
                    "show",
                    host + "-sleep-inhibit",
                    "-p",
                    "ActiveState",
                    "-p",
                    "MainPID",
                ]
            ).splitlines()
        )
        if fields["ActiveState"] != "active" or int(fields["MainPID"]) <= 0:
            return False
        leases = json.loads(
            core.read_command(
                [
                    "busctl",
                    "--system",
                    "--auto-start=no",
                    "--json=short",
                    "call",
                    "org.freedesktop.login1",
                    "/org/freedesktop/login1",
                    "org.freedesktop.login1.Manager",
                    "ListInhibitors",
                ]
            )
        )
        core.require(
            leases["type"] == "a(ssssuu)" and len(leases["data"]) == 1,
            "Unknown sleep inhibitor schema",
        )
        return any(
            "sleep" in entry[0].split(":")
            and entry[1] == host + "-builder"
            and entry[3] == "block"
            and entry[4] == 0
            and entry[5] == int(fields["MainPID"])
            for entry in leases["data"][0]
        )

    core.bounded_wait(ready, 5, "The diagnostic sleep inhibitor is not held")


def open_hello(core, controller, request_debug=False):
    """Return a held channel lease and HELLO metadata, without reading memory."""
    core.transport(controller)
    node = Path("/dev/embedded-sdx55-sahara").resolve(strict=True)
    fd = os.open(node, os.O_RDWR | os.O_NONBLOCK | os.O_CLOEXEC)
    try:
        ready, _, _ = select.select([fd], [], [], 10)
        core.require(ready, "Held HELLO unavailable; no reset admitted")
        packet = os.read(fd, 1024)
        core.require(len(packet) == 48, "Invalid held HELLO length")
        fields = struct.unpack("<12I", packet)
        core.require(fields[:2] == (1, 48), "Invalid held HELLO command")
        core.require(fields[5] == 0, "Qualification requires image-transfer mode 0")
        hello = {"command": 1, "length": 48, "mode": 0, "response_bytes": 0}
        if request_debug:
            core.require(fields[2:4] == (2, 1), "Unsupported Sahara protocol version")
            # Enter command mode before CMD_SWITCH_MODE; the initial HELLO
            # state does not accept that command. CMD_READY contains no data.
            response = struct.pack("<12I", 2, 48, 2, 1, 0, 3, *([0] * 6))
            core.require(
                os.write(fd, response) == len(response),
                "Incomplete command-mode response; no retry",
            )
            ready, _, _ = select.select([fd], [], [], 10)
            core.require(ready, "Command mode did not become ready; no reset admitted")
            core.require(
                os.read(fd, 1024) == struct.pack("<2I", 11, 8),
                "Unexpected command-mode response; no reset admitted",
            )
            # CMD_SWITCH_MODE is a protocol request, not evidence of success.
            # Only the unchanged loader can subsequently admit recovery from
            # the target's real mode-2 HELLO. Never request a memory table.
            packet = struct.pack("<3I", 12, 12, 2)
            core.require(
                os.write(fd, packet) == len(packet),
                "Incomplete debug request; no retry",
            )
            hello.update(
                response_bytes=len(response) + len(packet),
                command_ready=True,
                requested_mode=2,
            )
        return fd, hello
    except BaseException:
        os.close(fd)
        raise


def observe_hello(core, controller, request_debug=False):
    """Read a held HELLO, closing the channel before returning metadata."""
    fd, hello = open_hello(core, controller, request_debug=request_debug)
    try:
        return hello
    finally:
        os.close(fd)


def qualify(core, request_debug=False):
    """Exercise boot-owned recovery from a labelled, controlled startup."""

    class HeldStartupDevice(core.Rc2Device):
        admission_reason = "controlled held image-transfer HELLO qualification"

    class DebugRequestDevice(core.Rc2Device):
        held_fd = None

        def close_held(self):
            if self.held_fd is not None:
                os.close(self.held_fd)
                self.held_fd = None

        def transfer(self):
            try:
                # The last WWAN close stops the channel. Keep our lease until
                # the real loader joins, then release it before any reset.
                return super().transfer()
            finally:
                self.close_held()

    with (core.STATE / "owner.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        observation = core.STATE / "qualification-hello.json"
        core.require(
            not observation.exists()
            and not (core.STATE / "reset-attempt.json").exists(),
            "Held startup qualification already attempted",
        )
        device_type = DebugRequestDevice if request_debug else HeldStartupDevice
        device = device_type(lock.fileno())
        device.guard()
        wait_inhibitor(core)
        try:
            if request_debug:
                device.held_fd, hello = open_hello(
                    core, device.controller, request_debug=True
                )
            else:
                hello = observe_hello(core, device.controller)
            hello.update(
                boot=Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
                kernel=core.KERNEL,
                classification=(
                    "controlled debug request; not a spontaneous firmware crash"
                    if request_debug
                    else "controlled held startup; not an abnormal debug boot"
                ),
            )
            with observation.open("x") as output:
                json.dump(hello, output)
                output.write("\n")
                output.flush()
                os.fsync(output.fileno())
            if request_debug:
                print(
                    "Requested debug mode; awaiting the real loader result", flush=True
                )
                core.boot(device)
                core.require(
                    (core.STATE / "reset-attempt.json").exists(),
                    "Modem did not enter debug mode; no recovery qualified",
                )
                return
            print(
                "Qualifying held image-transfer mode 0; no HELLO response sent",
                flush=True,
            )
            result = core.recovery_transfer(device)
            core.require(
                result == 0, f"Qualified firmware transfer failed with status {result}"
            )
            device.verify_mission()
        finally:
            if request_debug:
                device.close_held()


def main():
    os.umask(0o077)
    if sys.argv[1:] not in ([], ["--request-debug"]):
        raise RuntimeError("Unsupported qualification arguments")
    request_debug = bool(sys.argv[1:])
    spec = importlib.util.spec_from_file_location("sdx55_boot", SUPERVISOR)
    core = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(core)
    try:
        if take_admission(core, request_debug=request_debug):
            qualify(core, request_debug=request_debug)
        else:
            # A later boot retains ordinary typed debug recovery, rather than
            # repeating the deliberately held-startup test.
            sys.argv = [SUPERVISOR, "--rc2-recovery"]
            core.main()
    except (
        core.BootFailure,
        OSError,
        ValueError,
        configparser.Error,
        subprocess.TimeoutExpired,
    ) as error:
        print(f"Startup qualification stopped: {error}", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()

"""Single-owner embedded modem boot transfer and bounded debug-mode recovery.

Only the loader's validated debug HELLO result authorizes a recovery attempt.
This service owns firmware transfer, not radio policy or runtime crash recovery.
"""

import configparser
import fcntl
import json
import os
import re
import signal
import stat
import subprocess
import sys
import time
from pathlib import Path

DEBUG_MODE = 75
PCI = Path("/sys/bus/pci/devices/0002:01:00.0")
TOPOLOGY = Path(
    "/sys/devices/platform/soc@0/1c10000.pcie/pci0002:00/0002:00:00.0/0002:01:00.0"
)
STATE = Path("/run/embedded-sdx55-boot")
SAHARA = Path("/dev/embedded-sdx55-sahara")
WWAN = Path("/sys/class/wwan")
LOADER = "@loader@/bin/mhi-sahara-readonly"
KERNEL = "@kernel@"
HOST = Path("/sys/bus/platform/devices/1c10000.pcie")
DRIVER = Path("/sys/bus/platform/drivers/qcom-pcie")
AUTOPROBE = Path("/sys/bus/pci/drivers_autoprobe")
PCI_DEVICES = Path("/sys/bus/pci/devices")
RESET_SEQUENCE = Path("/sys/bus/platform/devices/sdx55-lifecycle/warm_reset_once")
MODULE = "/readonly/firmware/image/modem_pr/so/662_0_0.mbn"
MODULE_SHA256 = "dd00d2422751b0cdbdfb67428c45f70254c43c6e013fda10bc2731cd87b35148"
MODULE_RANGES = {
    (0, 52),
    (52, 160),
    (4096, 8192),
    (0, 4096),
    (12288, 70676),
    (86016, 519924),
}
OWNERS = (
    "embedded-sdx55-runtime",
    "embedded-sdx55-efs-service",
    "ModemManager",
    "oneplus8-voice-runtime",
    "oneplus8-voice-route",
    "oneplus8-voice-pcm",
    "oneplus8-voice-prepare",
    "embedded-sdx55-online",
    "oneplus8-ims",
)


class BootFailure(RuntimeError):
    pass


class ObservationTimeout(BootFailure):
    """A read-only child timed out and was successfully reaped."""


class UnjoinedChildError(BootFailure):
    """A cancelled kernel operation may still finish; never admit another effect."""


def require(condition, message):
    if not condition:
        raise BootFailure(message)


def boot(device):
    result = device.transfer()
    if result == DEBUG_MODE:
        result = recovery_transfer(device)
    require(result == 0, f"Firmware transfer failed with status {result}")
    device.verify_mission()


def recovery_transfer(device):
    """One admitted recovery, shared with the separate hardware qualification."""
    device.guard()
    device.admit_reset()
    # Deliberate Cellular Off takes precedence even after admission.
    device.guard()
    device.reset()
    device.wait_transport()
    device.guard()
    return device.transfer()


def command(argv, timeout, capture=False, pass_fds=(), quiet_stderr=False):
    """Bound child execution and cleanup; never retry an ambiguous effect."""
    child = subprocess.Popen(
        argv,
        text=True,
        start_new_session=True,
        pass_fds=pass_fds,
        stdout=subprocess.PIPE if capture else None,
        stderr=subprocess.DEVNULL if quiet_stderr else None,
    )
    try:
        output, _ = child.communicate(timeout=timeout)
    except BaseException:
        try:
            os.killpg(child.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            child.communicate(timeout=2)
        except subprocess.TimeoutExpired as error:
            raise UnjoinedChildError(
                "Child still running after cancellation; no retry"
            ) from error
        raise
    return child.returncode, output.strip() if output is not None else None


def read_command(argv):
    try:
        status, output = command(argv, 5, capture=True)
    except subprocess.TimeoutExpired:
        # A joined, read-only probe timed out. Let its caller decide whether
        # to wait or fail closed. Never resubmit a manager or kernel action.
        raise ObservationTimeout("Recovery observation timed out") from None
    require(status == 0, "Recovery observation failed")
    return output


def desired_enabled():
    """Use NetworkManager's live policy and its persisted boot intent."""
    policy = configparser.ConfigParser(interpolation=None)
    policy.read_string(Path("/var/lib/NetworkManager/NetworkManager.state").read_text())
    durable = policy.getboolean("main", "WWANEnabled")
    networking = policy.getboolean("main", "NetworkingEnabled")
    live = read_command(["nmcli", "-t", "-f", "WWAN", "radio"])
    require(live in ("enabled", "disabled"), "Unknown Cellular intent")
    return durable and networking and live == "enabled"


def cellular_intent():
    """An unreadable policy grants no authority to start the radio."""
    try:
        enabled = desired_enabled()
    except UnjoinedChildError:
        raise
    except (BootFailure, configparser.Error, OSError, ValueError):
        return None
    return enabled if type(enabled) is bool else None


def validate_device(reset_policy="bus"):
    require(PCI.resolve(strict=True) == TOPOLOGY, "Unexpected PCI topology")
    for name, value in (
        ("vendor", "0x17cb"),
        ("device", "0x0306"),
        ("subsystem_vendor", "0x17cb"),
        ("subsystem_device", "0x010c"),
    ):
        require((PCI / name).read_text().strip() == value, "Unexpected modem identity")
    require(
        (PCI / "driver").resolve().name == "mhi-pci-generic", "Unexpected PCI driver"
    )
    # The operational owner shares identity validation but never invokes a
    # generic PCI reset. Legacy callers retain their exact method requirement.
    if reset_policy is not None:
        require(
            (PCI / "reset_method").read_text().strip() == reset_policy,
            "Unexpected reset method",
        )
    # A bus reset must not affect another function, endpoint or PCI bridge.
    siblings = {
        p.name
        for p in TOPOLOGY.parent.iterdir()
        if re.fullmatch(r"[0-9a-f]{4}:[0-9a-f]{2}:[0-9a-f]{2}\.[0-7]", p.name)
    }
    require(siblings == {PCI.name}, "Shared reset bus")
    controllers = [p for p in PCI.iterdir() if re.fullmatch(r"mhi[0-9]+", p.name)]
    require(len(controllers) == 1, "Ambiguous MHI controller")
    return controllers[0].resolve(strict=True)


def transport(controller):
    node = SAHARA.resolve(strict=True)
    require(stat.S_ISCHR(node.stat().st_mode), "Missing Sahara character device")
    sysfs = WWAN / node.name
    require(
        sysfs.resolve(strict=True).is_relative_to(controller), "Wrong Sahara endpoint"
    )
    return sysfs, sysfs.stat().st_ino


def owners_idle():
    for unit in OWNERS:
        output = read_command(
            [
                "systemctl",
                "show",
                unit + ".service",
                "-p",
                "ActiveState",
                "-p",
                "MainPID",
                "-p",
                "ControlPID",
            ]
        )
        fields = dict(line.split("=", 1) for line in output.splitlines())
        require(
            fields.get("ActiveState") in ("inactive", "failed")
            and fields.get("MainPID") == fields.get("ControlPID") == "0",
            "Runtime owner is not idle",
        )


def bounded_wait(probe, seconds, description):
    deadline = time.monotonic() + seconds
    while True:
        if probe():
            return
        require(time.monotonic() < deadline, description)
        time.sleep(0.2)


class Device:
    recovery_method = "pci-bus"
    admission_reason = "validated Sahara debug HELLO"

    def __init__(self, lock_fd=None):
        self.lock_fd = lock_fd
        self.controller = validate_device()
        self.old_transport = None

    def validate(self):
        return validate_device()

    def transfer(self):
        self.validate()
        transport(self.controller)
        result, _ = command(
            [
                LOADER,
                "/dev/embedded-sdx55-sahara",
                "/etc/embedded-sdx55/firmware",
                "/etc/embedded-sdx55/image-manifest",
            ],
            90,
            pass_fds=(self.lock_fd,),
        )
        return result

    def guard(self):
        require(
            Path("/run/booted-system/kernel").resolve().parent == Path(KERNEL),
            "Recovery requires the matching booted kernel",
        )
        require(desired_enabled(), "Cellular is off; automatic reset suppressed")
        require(self.validate() == self.controller, "MHI identity changed")
        children = {
            p.name
            for p in self.controller.iterdir()
            if p.name.startswith(self.controller.name + "_")
        }
        require(
            children == {self.controller.name + "_FIREHOSE"},
            "Modem has runtime channels; boot recovery refused",
        )
        owners_idle()

    def admit_reset(self):
        path, self.old_transport = transport(self.controller)
        # Pin the old kobject while comparing replacement inode identity.
        self.transport_fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
        receipt = {
            "boot": Path("/proc/sys/kernel/random/boot_id").read_text().strip(),
            "reason": self.admission_reason,
            "attempts": 1,
            "kernel": KERNEL,
            "method": self.recovery_method,
        }
        with (STATE / "reset-attempt.json").open("x") as output:
            json.dump(receipt, output)
            output.write("\n")
            output.flush()
            os.fsync(output.fileno())
        print("Modem boot recovery: admitted one reset for this boot", flush=True)

    def reset(self):
        # The child owns the potentially blocking sysfs write. Admission is
        # retained if the kernel fails or the child cannot be reaped promptly.
        result, _ = command(
            [sys.executable, "-I", "-B", __file__, "--reset-child", str(self.lock_fd)],
            25,
            pass_fds=(self.lock_fd,),
        )
        require(result == 0, "PCI reset failed; no retry")

    def wait_transport(self):
        def fresh():
            try:
                _, inode = transport(self.controller)
                return inode != self.old_transport
            except FileNotFoundError:
                return False

        bounded_wait(fresh, 30, "Fresh Sahara transport did not appear")
        os.close(self.transport_fd)
        self.transport_fd = None
        print(
            "Fresh Sahara transport verified; retrying manifest-bound transfer",
            flush=True,
        )

    def verify_mission(self):
        def ready():
            # These runtime-only channels are created after MHI Mission.
            required = (
                self.controller / (self.controller.name + "_IP_HW0"),
                self.controller / (self.controller.name + "_EFS"),
            )
            return all(path.exists() for path in required)

        bounded_wait(ready, 20, "Firmware transfer ended without runtime channels")
        print("Firmware transfer complete and Mission channels verified", flush=True)


def write_sysfs(path, data):
    # Buffered I/O may retry a failed flush when closing, repeating the reset.
    # Submit one write and reject every ambiguous outcome without a retry.
    fd = os.open(path, os.O_WRONLY | os.O_CLOEXEC)
    try:
        require(os.write(fd, data) == len(data), "Incomplete reset write; no retry")
    finally:
        os.close(fd)


def reset_register(path):
    write_sysfs(path, b"1\n")


def rc2_policy_guard():
    require(desired_enabled(), "Cellular is off; RC2 recovery suppressed")
    require(
        Path("/run/booted-system/kernel").resolve().parent == Path(KERNEL),
        "Booted kernel does not match RC2 recovery",
    )
    compatible = (
        Path("/sys/firmware/devicetree/base/compatible").read_bytes().split(b"\0")
    )
    require(b"oneplus,instantnoodle" in compatible, "Unsupported modem board")
    owners_idle()
    require(not Path("/run/sdx55-handoff-allow-voice").exists(), "Voice is admitted")
    require(
        not any(Path("/sys/module").glob("*voice*mailbox*")),
        "Voice mailbox remains loaded",
    )
    require(
        RESET_SEQUENCE.stat().st_uid == 0
        and RESET_SEQUENCE.stat().st_mode & 0o777 == 0o200,
        "Missing reviewed reset owner",
    )
    kernel_log = read_command(["journalctl", "-b", "-k", "--no-pager", "-o", "cat"])
    require(
        "Linux version " in kernel_log
        and not re.search(r"PM: suspend entry|PM: suspend exit", kernel_log),
        "RC2 removal after suspend is not qualified",
    )


def rc2_host_guard(bound):
    require(
        (HOST / "driver").exists() == bound
        and (HOST / "pci0002:00").exists() == bound
        and PCI.exists() == bound,
        "Unexpected RC2 attachment",
    )
    if not bound:
        require(not Path("/sys/class/pci_bus/0002:00").exists(), "RC2 bus remains")
        for path in (
            "/dev/embedded-sdx55-sahara",
            "/dev/embedded-sdx55-efs",
            "/sys/class/net/mhi_hwip0",
        ):
            require(not Path(path).exists(), "Modem transport remains after removal")
        return
    require((HOST / "driver").resolve() == DRIVER.resolve(), "Unexpected RC2 driver")
    require(
        (HOST / "power/runtime_status").read_text().strip() == "active",
        "RC2 is not powered",
    )
    require(PCI.resolve().is_relative_to(HOST.resolve()), "Endpoint is outside RC2")
    for name, expected in (
        ("vendor", "0x17cb"),
        ("device", "0x0306"),
        ("subsystem_vendor", "0x17cb"),
        ("subsystem_device", "0x010c"),
    ):
        require(
            (PCI / name).read_text().strip() == expected,
            "Unexpected RC2 endpoint identity",
        )
    with (PCI / "config").open("rb", buffering=0) as config:
        require(
            config.read(4) == bytes.fromhex("cb170603"), "PCI endpoint is inaccessible"
        )


class Rc2Device(Device):
    """Diagnostic stock reset sequence; never use generic PCI bus reset."""

    recovery_method = "rc2-power-cycle"
    reset_policy = "bus"

    def validate(self):
        return validate_device(self.reset_policy)

    def guard(self):
        super().guard()
        self.recovery_guard(True)

    def recovery_guard(self, bound):
        rc2_policy_guard()
        rc2_host_guard(bound)

    def operation(self, action, seconds):
        result, _ = command(
            [
                sys.executable,
                "-I",
                "-B",
                __file__,
                "--rc2-child",
                action,
                str(self.lock_fd),
            ],
            seconds,
            pass_fds=(self.lock_fd,),
        )
        require(result == 0, f"RC2 {action} failed; no retry")

    def shutdown_records(self):
        log = read_command(
            [
                "journalctl",
                "-b",
                "-k",
                "-o",
                "cat",
                "--no-pager",
            ]
        )
        return re.findall(
            r"0002:01:00\.0: Embedded shutdown PCI state=(\S+) result=(-?\d+)", log
        )

    def reset(self):
        self.recovery_guard(True)
        before = self.shutdown_records()
        self.operation("unbind", 35)
        self.recovery_guard(False)
        require(
            self.shutdown_records() == before + [("D3hot", "0")],
            "RC2 teardown did not acknowledge D3hot",
        )
        time.sleep(3.2)
        self.operation("power-cycle", 10)
        time.sleep(1)
        self.recovery_guard(False)
        require(AUTOPROBE.read_text().strip() == "1", "PCI probing is already blocked")
        existing = {path.name for path in PCI_DEVICES.iterdir()}
        joined, attachment_ready = True, False
        try:
            write_sysfs(AUTOPROBE, b"0\n")
            require(AUTOPROBE.read_text().strip() == "0", "PCI probing remains enabled")
            try:
                self.operation("bind", 35)
            except UnjoinedChildError:
                joined = False
                raise
            self.recovery_guard(True)
            require(
                not (PCI / "driver").exists(), "Endpoint attached before reset policy"
            )
            require(
                {path.name for path in PCI_DEVICES.iterdir()}
                == existing | {"0002:00:00.0", "0002:01:00.0"},
                "Unexpected PCI enumeration",
            )
            write_sysfs(PCI / "reset_method", b"\n")
            require(
                (PCI / "reset_method").read_text().strip() == "",
                "Generic PCI reset remains enabled",
            )
            attachment_ready = True
        finally:
            if attachment_ready or (joined and not PCI.exists()):
                write_sysfs(AUTOPROBE, b"1\n")
        self.recovery_guard(True)
        self.operation("probe", 20)
        self.reset_policy = ""

    def wait_transport(self):
        def fresh():
            try:
                controller = self.validate()
                _, inode = transport(controller)
                if inode != self.old_transport:
                    self.controller = controller
                    return True
            except FileNotFoundError:
                pass
            return False

        bounded_wait(fresh, 30, "Fresh RC2 Sahara transport did not appear")
        os.close(self.transport_fd)
        self.transport_fd = None
        print(
            "Fresh RC2 transport verified; starting one manifest transfer", flush=True
        )

    def verify_mission(self):
        super().verify_mission()
        path = STATE / "reset-attempt.json"
        if path.exists():
            receipt = json.loads(path.read_text())
            require(
                receipt["boot"]
                == Path("/proc/sys/kernel/random/boot_id").read_text().strip()
                and receipt["kernel"] == KERNEL
                and receipt["method"] == self.recovery_method,
                "Recovery receipt changed",
            )
            receipt.update(
                phase="Mission confirmed",
                controller=self.controller.name,
                mission_monotonic=time.monotonic(),
            )
            pending = path.with_suffix(".pending")
            with pending.open("x") as output:
                json.dump(receipt, output)
                output.flush()
                os.fsync(output.fileno())
            pending.replace(path)


def runtime_acknowledged(log):
    """Accept completed immutable ELF reads, not queued or merely sent bytes."""
    advertised = re.findall(r"runtime module advertised .*sha256=([a-f0-9]{64})", log)
    require(advertised == [MODULE_SHA256], "Runtime provider identity changed")
    path, accepted, acknowledged = None, None, set()
    for line in log.splitlines():
        request = re.search(r"request opcode=(\d+) path=(\S+) bytes=", line)
        if request:
            path = request[2] if request[1] == "1" else None
            accepted = None
        extent = re.search(r"RRQ accepted seek=(\d+) length=(\d+) ", line)
        if extent:
            accepted = tuple(map(int, extent.groups()))
        complete = re.search(
            r"RRQ result=(-?\d+) acked_blocks=\d+ acked_bytes=(\d+) ", line
        )
        if complete and accepted:
            if (
                path == MODULE
                and complete[1] == "1"
                and int(complete[2]) == accepted[1]
            ):
                acknowledged.add(accepted)
            accepted = None
    return MODULE_RANGES.issubset(acknowledged)


def runtime_ready():
    """Fence readiness to this boot, reset receipt and live provider invocation."""
    receipt_path = STATE / "reset-attempt.json"
    if not receipt_path.exists():
        # Ordinary startup retains its established policy. Only the recovered
        # firmware instance requires the stronger module-loading proof.
        time.sleep(10)
        return
    receipt = json.loads(receipt_path.read_text())
    boot_id = Path("/proc/sys/kernel/random/boot_id").read_text().strip()
    require(
        receipt["boot"] == boot_id
        and receipt["kernel"] == KERNEL
        and receipt["method"] == "rc2-power-cycle"
        and receipt["phase"] == "Mission confirmed",
        "Recovered runtime identity is incomplete",
    )
    require(
        Path("/run/booted-system/kernel").resolve().parent == Path(KERNEL),
        "Recovered runtime kernel changed",
    )

    def provider():
        fields = dict(
            line.split("=", 1)
            for line in read_command(
                [
                    "systemctl",
                    "show",
                    "embedded-sdx55-runtime",
                    "-p",
                    "InvocationID",
                    "-p",
                    "MainPID",
                    "-p",
                    "ActiveState",
                ]
            ).splitlines()
        )
        require(
            fields["ActiveState"] in ("activating", "active")
            and int(fields["MainPID"]) > 0,
            "Runtime provider stopped",
        )
        require(
            re.fullmatch(r"[a-f0-9]{32}", fields["InvocationID"]),
            "Missing runtime generation",
        )
        return fields

    owner = provider()
    deadline = time.monotonic() + 45
    while True:
        require(provider() == owner, "Runtime provider generation changed")
        log = read_command(
            [
                "journalctl",
                "-b",
                "_SYSTEMD_INVOCATION_ID=" + owner["InvocationID"],
                "-o",
                "cat",
                "--no-pager",
            ]
        )
        if "runtime module advertised " in log and runtime_acknowledged(log):
            break
        require(
            time.monotonic() < deadline,
            "Runtime module acknowledgments missing; radio remains held",
        )
        time.sleep(0.2)
    require(provider() == owner, "Runtime provider changed after acknowledgments")
    require(
        json.loads(receipt_path.read_text()) == receipt,
        "Recovery receipt changed during readiness",
    )
    with (STATE / "runtime-ready.json").open("x") as output:
        json.dump(
            {
                "boot": boot_id,
                "kernel": KERNEL,
                "provider": owner["InvocationID"],
                "module_sha256": MODULE_SHA256,
                "acknowledged_bytes": 603100,
            },
            output,
        )
        output.flush()
        os.fsync(output.fileno())
    print(
        "Recovered runtime ELF ranges acknowledged; radio prerequisite complete",
        flush=True,
    )


def rc2_child(action):
    require(
        action in ("unbind", "power-cycle", "bind", "probe"), "Unsupported RC2 action"
    )
    rc2_policy_guard()
    rc2_host_guard(action in ("unbind", "probe"))
    if action in ("unbind", "bind"):
        if action == "bind":
            require(AUTOPROBE.read_text().strip() == "0", "PCI probing is not fenced")
        write_sysfs(DRIVER / action, b"1c10000.pcie\n")
    elif action == "power-cycle":
        write_sysfs(RESET_SEQUENCE, b"power-cycle\n")
    else:
        require(not (PCI / "driver").exists(), "Endpoint already attached")
        require(
            (PCI / "reset_method").read_text().strip() == "",
            "Generic reset policy was not cleared",
        )
        require(AUTOPROBE.read_text().strip() == "1", "PCI probing remains fenced")
        for address in ("0002:00:00.0", "0002:01:00.0"):
            write_sysfs(Path("/sys/bus/pci/drivers_probe"), (address + "\n").encode())


def main():
    os.umask(0o077)
    if sys.argv[1:2] == ["--operational-coordinator"]:
        require(len(sys.argv) == 2, "Invalid coordinator arguments")
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        sys.modules["boot"] = sys.modules[__name__]
        from coordinator import main as run_coordinator
        run_coordinator()
        return
    if sys.argv[1:2] == ["--operational-service-gate"]:
        require(len(sys.argv) == 3, "Invalid service gate arguments")
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        sys.modules["boot"] = sys.modules[__name__]
        from services import gate_child
        gate_child(sys.argv[2])
        return
    if sys.argv[1:2] == ["--operational-action-child"]:
        require(len(sys.argv) == 6, "Invalid action child arguments")
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        sys.modules["boot"] = sys.modules[__name__]
        from recovery import child
        child(*sys.argv[2:])
        return
    if len(sys.argv) == 4 and sys.argv[1] == "--operational-transfer-child":
        # -I excludes script directories. Import only the packaged sibling
        # modules from this immutable script location, never the caller's cwd.
        sys.path.insert(0, str(Path(__file__).resolve().parent))
        # Helpers share this entry's constants and exception class rather than
        # importing a second copy named boot while this one is __main__.
        sys.modules["boot"] = sys.modules[__name__]
        from firmware import child
        child(sys.argv[2], sys.argv[3])
        return
    if sys.argv[1:] == ["--radio-intent"]:
        sys.exit(0 if desired_enabled() else 3)
    if sys.argv[1:] == ["--runtime-ready"]:
        runtime_ready()
        return
    rc2_action = len(sys.argv) == 4 and sys.argv[1] == "--rc2-child"
    if (len(sys.argv) == 3 and sys.argv[1] == "--reset-child") or rc2_action:
        inherited = os.fstat(int(sys.argv[-1]))
        owner = (STATE / "owner.lock").stat()
        require(
            (inherited.st_dev, inherited.st_ino) == (owner.st_dev, owner.st_ino),
            "Missing inherited ownership lock",
        )
        # This internal subprocess retains the service sandbox and parent lock.
        receipt = json.loads((STATE / "reset-attempt.json").read_text())
        require(
            receipt["boot"]
            == Path("/proc/sys/kernel/random/boot_id").read_text().strip()
            and receipt["kernel"] == KERNEL
            and receipt["attempts"] == 1,
            "Reset admission identity changed",
        )
        if rc2_action:
            require(receipt["method"] == "rc2-power-cycle", "Wrong reset method")
            rc2_child(sys.argv[2])
        else:
            require(receipt["method"] == "pci-bus", "Wrong reset method")
            Device().guard()
            reset_register(PCI / "reset")
        return
    require(sys.argv[1:] in ([], ["--rc2-recovery"]), "Unsupported arguments")
    with (STATE / "owner.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        device_type = Rc2Device if sys.argv[1:] else Device
        boot(device_type(lock.fileno()))


if __name__ == "__main__":
    try:
        main()
    except (
        BootFailure,
        OSError,
        ValueError,
        configparser.Error,
        subprocess.TimeoutExpired,
    ) as error:
        print(f"Modem boot stopped: {error}", file=sys.stderr)
        sys.exit(1)

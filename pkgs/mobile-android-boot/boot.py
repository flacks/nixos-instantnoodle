"""Install generation-bound Android v2 images without Android runtime tools.

NixOS owns profile selection. This program owns the boot partition and a bounded
current/previous transaction record. A verified write is not power-loss atomic.
"""

import argparse
import fcntl
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import stat
import struct
import subprocess
import sys
from pathlib import Path

PAGE = 4096
LIMIT = 96 * 1024 * 1024
# Stock OnePlus ABL forwards 511 bytes and ignores Android's extra_cmdline field.
OEM_COMMAND_LINE_LIMIT = 511
NAMESPACE = "org.mobile-nixos.android.v1"
STATE = Path("/var/lib/mobile-nixos/boot")
ROOTS = Path("/nix/var/nix/gcroots")
BOOTED = Path("/run/booted-system")
CURRENT_SYSTEM = Path("/run/current-system")
PROFILE = Path("/nix/var/nix/profiles/system")
BOOT_ID = Path("/proc/sys/kernel/random/boot_id")
CMDLINE = Path("/proc/cmdline")
SYSTEM = re.compile(r"/nix/store/[a-z0-9]{32}-nixos-system-[A-Za-z0-9+_.-]+")
IMAGE = re.compile(r"[0-9a-f]{64}\.img")


class BootError(RuntimeError):
    pass


def require(condition, message):
    if not condition:
        raise BootError(message)


def run(*args):
    return subprocess.check_output(args, text=True).strip()


def file_hash(path):
    digest = hashlib.sha256()
    with Path(path).open("rb") as source:
        for data in iter(lambda: source.read(1024 * 1024), b""):
            digest.update(data)
    return digest.hexdigest()


def fsync_directory(path):
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def json_write(path, value):
    temporary = path.with_name("." + path.name + ".writing")
    with temporary.open("w") as stream:
        json.dump(value, stream, indent=2)
        stream.write("\n")
        stream.flush()
        os.fsync(stream.fileno())
    temporary.replace(path)
    fsync_directory(path.parent)


def json_read(path):
    return json.loads(path.read_text())


def pin(label, system):
    path = ROOTS / ("mobile-android-" + label)
    temporary = path.with_name(path.name + ".writing")
    temporary.unlink(missing_ok=True)
    temporary.symlink_to(system)
    temporary.replace(path)
    fsync_directory(ROOTS)


def load_system(system, policy, bootstrap=False):
    system = str(Path(system).resolve(strict=True))
    require(SYSTEM.fullmatch(system), "Expected an immutable NixOS system path")
    document = json_read(Path(system) / "boot.json")
    spec = document["org.nixos.bootspec.v1"]
    require(spec["system"] == "aarch64-linux", "Expected an aarch64 system")
    require(
        spec["toplevel"] == system and spec["init"] == system + "/init",
        "Bootspec system identity does not match its store path",
    )
    metadata = policy if bootstrap else document[NAMESPACE]
    for key in (
        "version",
        "device",
        "hostname",
        "compatible",
        "rootUuid",
        "partition",
        "partitionUuid",
        "partitionSize",
    ):
        require(metadata[key] == policy[key], "Foreign boot policy: " + key)
    require(
        metadata["version"] == 1 and metadata["partitionSize"] == LIMIT,
        "Unsupported boot policy",
    )
    require(
        Path(spec["kernel"]).resolve() == (Path(system) / "kernel").resolve(),
        "Kernel does not match the selected generation",
    )
    initrd = str((Path(system) / "initrd").resolve(strict=True))
    if not bootstrap:
        require(
            initrd == str(Path(metadata["initrd"]).resolve(strict=True)),
            "Initrd does not match the selected generation",
        )
    references = run("nix-store", "-qR", system).splitlines()
    subprocess.run(["nix-store", "--check-validity", *references], check=True)
    return system, spec, metadata, initrd


def command_line(spec, system=None):
    parameters = spec["kernelParams"]
    require(
        all(
            isinstance(p, str) and p and not any(c.isspace() for c in p)
            for p in parameters
        ),
        "Invalid kernel parameters",
    )
    require(
        not any(
            p.startswith(("init=", "mobile-nixos.generation=")) for p in parameters
        ),
        "Generation selection is installer-owned",
    )
    if system is not None:
        parameters = [*parameters, "mobile-nixos.generation=" + system]
    data = " ".join(parameters).encode("ascii")
    # Include the generation selector and leave its terminating NUL in cmdline.
    require(
        len(data) <= OEM_COMMAND_LINE_LIMIT,
        "Boot parameters exceed the 511-byte OEM command-line limit",
    )
    return data


def set_command(header, command):
    encoded = command.ljust(1536, b"\0")
    header[64:576] = encoded[:512]
    header[608:1632] = encoded[512:]


def geometry(metadata):
    header = metadata["header"]
    flash = header["flash"]
    base = int(flash["offset_base"], 0)
    values = (
        base + int(flash["offset_kernel"], 0),
        base + int(flash["offset_ramdisk"], 0),
        base + int(flash["offset_tags"], 0),
        base + int(header["dtb_offset"], 0),
    )
    require(
        header["header_version"] == "2"
        and int(flash["pagesize"], 0) == PAGE
        and header["dt"] is None,
        "Unsupported Android boot geometry",
    )
    require(all(0 <= x < 2**32 for x in values), "Invalid load addresses")
    return values


def image_header(path, metadata):
    with Path(path).open("rb") as stream:
        header = bytearray(stream.read(PAGE))
    require(len(header) == PAGE and header[:8] == b"ANDROID!", "Invalid boot magic")

    def word(offset):
        return struct.unpack_from("<I", header, offset)[0]

    require(
        (word(36), word(40), word(1644)) == (PAGE, 2, 1660),
        "Unsupported Android header",
    )
    require(
        not word(24)
        and not word(28)
        and not word(1632)
        and not struct.unpack_from("<Q", header, 1636)[0],
        "Unexpected second-stage or recovery payload",
    )
    require(
        (word(12), word(20), word(32), struct.unpack_from("<Q", header, 1652)[0])
        == geometry(metadata),
        "Boot load addresses differ from device policy",
    )
    return header


def payload_matches(image, offset, path, size):
    require(Path(path).stat().st_size == size, "Boot payload size mismatch")
    with Path(image).open("rb") as packed, Path(path).open("rb") as source:
        packed.seek(offset)
        remaining = size
        while remaining:
            length = min(remaining, 1024 * 1024)
            require(packed.read(length) == source.read(length), "Boot payload mismatch")
            remaining -= length


def render(system, spec, metadata, initrd, output, bound=True):
    addresses = geometry(metadata)
    sources = [Path(spec["kernel"]), Path(initrd), Path(metadata["dtb"])]
    sizes = [path.stat().st_size for path in sources]
    require(all(0 < size < LIMIT for size in sizes), "Empty or oversized payload")
    with sources[2].open("rb") as stream:
        require(
            struct.unpack(">II", stream.read(8)) == (0xD00DFEED, sizes[2]),
            "Invalid device-tree envelope",
        )
    image_size = PAGE + sum((size + PAGE - 1) // PAGE * PAGE for size in sizes)
    require(image_size <= LIMIT, "Boot image exceeds the partition")
    header = bytearray(PAGE)
    header[:8] = b"ANDROID!"
    for offset, value in [
        (8, sizes[0]),
        (12, addresses[0]),
        (16, sizes[1]),
        (20, addresses[1]),
        (32, addresses[2]),
        (36, PAGE),
        (40, 2),
        (1644, 1660),
        (1648, sizes[2]),
    ]:
        struct.pack_into("<I", header, offset, value)
    struct.pack_into("<Q", header, 1652, addresses[3])
    set_command(header, command_line(spec, system if bound else None))
    identifier = hashlib.sha1()
    for index, (path, size) in enumerate(zip(sources, sizes)):
        with path.open("rb") as stream:
            for chunk in iter(lambda: stream.read(1024 * 1024), b""):
                identifier.update(chunk)
        identifier.update(struct.pack("<I", size))
        if index == 1:
            # Absent second-stage and recovery payload sizes are hashed too.
            identifier.update(bytes(8))
    header[576:608] = identifier.digest().ljust(32, b"\0")
    with Path(output).open("xb") as stream:
        stream.write(header)
        for path, size in zip(sources, sizes):
            with path.open("rb") as source:
                shutil.copyfileobj(source, stream, 1024 * 1024)
            stream.write(bytes((-size) % PAGE))
        stream.truncate(LIMIT)
        stream.flush()
        os.fsync(stream.fileno())


def hardware_gate(policy, writing=True):
    require(os.geteuid() == 0, "Boot installation requires root")
    require(socket.gethostname() == policy["hostname"], "Wrong target hostname")
    compatible = Path("/proc/device-tree/compatible").read_bytes().split(b"\0")
    require(policy["compatible"].encode() in compatible, "Wrong device-tree model")
    parameters = Path("/proc/cmdline").read_text().split()
    require(
        [p for p in parameters if p.startswith("androidboot.slot_suffix=")]
        == ["androidboot.slot_suffix=_a"],
        "Only the Linux A slot is supported",
    )
    require(
        run("findmnt", "-n", "-o", "SOURCE", "/") == "/dev/mapper/mobile-root",
        "Expected the installed encrypted root",
    )
    require(
        run(
            "findmnt",
            "-n",
            "-o",
            "UUID",
            "--mountpoint",
            "/run/initramfs/oneplus8-storage",
        )
        == policy["rootUuid"],
        "Wrong physical root backing filesystem",
    )
    if writing:
        battery = Path("/sys/class/power_supply/bq27411-0")
        require(
            int((battery / "capacity").read_text()) >= policy["minimumCapacity"],
            "Battery is below the installation threshold",
        )
        require(
            0 < int((battery / "temp").read_text()) < policy["maximumTemperature"],
            "Battery temperature is outside the installation range",
        )
    part = Path("/dev/disk/by-partlabel") / policy["partition"]
    part = part.resolve(strict=True)
    require(stat.S_ISBLK(part.stat().st_mode), "Expected a block device")
    require(
        run("lsblk", "-dn", "-o", "PARTUUID", str(part)) == policy["partitionUuid"],
        "Wrong boot partition UUID",
    )
    require(
        int(run("blockdev", "--getsize64", str(part))) == LIMIT,
        "Unexpected boot partition size",
    )
    return part


def direct_copy(part, output):
    subprocess.run(
        [
            "dd",
            "if=" + str(part),
            "of=" + str(output),
            "bs=4194304",
            "count=24",
            "iflag=direct,fullblock",
            "conv=fsync",
            "status=none",
        ],
        check=True,
    )
    require(Path(output).stat().st_size == LIMIT, "Incomplete direct partition read")


def direct_hash(part):
    reader = subprocess.Popen(
        [
            "dd",
            "if=" + str(part),
            "bs=4194304",
            "count=24",
            "iflag=direct,fullblock",
            "status=none",
        ],
        stdout=subprocess.PIPE,
    )
    digest = hashlib.sha256()
    size = 0
    with reader.stdout:
        for data in iter(lambda: reader.stdout.read(1024 * 1024), b""):
            size += len(data)
            digest.update(data)
    require(reader.wait() == 0 and size == LIMIT, "Incomplete direct partition read")
    return digest.hexdigest()


def write_partition(part, image, expected):
    require(file_hash(image) == expected, "Prepared image digest changed")
    subprocess.run(
        [
            "dd",
            "if=" + str(image),
            "of=" + str(part),
            "bs=4194304",
            "count=24",
            "oflag=direct",
            "conv=fsync",
            "status=none",
        ],
        check=True,
    )
    subprocess.run(["blockdev", "--flushbufs", str(part)], check=True)
    require(direct_hash(part) == expected, "Durable boot readback mismatch")


def keep_image(path):
    digest = file_hash(path)
    dest = STATE / (digest + ".img")
    if dest.exists():
        require(file_hash(dest) == digest, "Existing retained image is corrupt")
        path.unlink()
    else:
        path.chmod(0o400)
        path.replace(dest)
    fsync_directory(STATE)
    return digest


def record_image(record):
    require(SYSTEM.fullmatch(record["system"]), "Invalid retained system identity")
    require(re.fullmatch(r"[0-9a-f]{64}", record["sha256"]), "Invalid image digest")
    path = STATE / (record["sha256"] + ".img")
    require(
        path.stat().st_size == LIMIT and file_hash(path) == record["sha256"],
        "Retained boot image is missing or corrupt",
    )
    return path


def prune():
    keep = {
        json_read(path)["sha256"] + ".img"
        for path in [STATE / "current.json", STATE / "previous.json"]
        if path.exists()
    }
    for path in STATE.iterdir():
        if IMAGE.fullmatch(path.name) and path.name not in keep:
            path.unlink()
    (ROOTS / "mobile-android-candidate").unlink(missing_ok=True)
    (ROOTS / "mobile-android-transaction-previous").unlink(missing_ok=True)
    fsync_directory(STATE)
    fsync_directory(ROOTS)


def commit(part, candidate, previous, previous_before, retained_previous=None):
    journal = STATE / "transaction.json"
    require(
        not journal.exists(), "An interrupted transaction requires explicit recovery"
    )
    previous_image = record_image(previous)
    retained_previous = retained_previous or previous
    record_image(retained_previous)
    require(
        direct_hash(part) == previous["sha256"],
        "Boot partition differs from retained state",
    )
    pin("current", previous["system"])
    pin("candidate", candidate["system"])
    if previous_before:
        pin("transaction-previous", previous_before["system"])
    pending = {
        "previous": previous,
        "candidate": candidate,
        "previous_before": previous_before,
        "retained_previous": retained_previous,
        "phase": "prepared",
    }
    json_write(journal, pending)
    writing = False
    try:
        pending["phase"] = "writing"
        json_write(journal, pending)
        candidate_image = record_image(candidate)
        writing = True
        write_partition(part, candidate_image, candidate["sha256"])
        json_write(STATE / "previous.json", retained_previous)
        json_write(STATE / "current.json", candidate)
        pin("previous", retained_previous["system"])
        pin("current", candidate["system"])
        journal.unlink()
        fsync_directory(STATE)
    except BaseException:
        # Keep the journal and retained images if recovery itself fails.
        # Recreate it if the final directory flush failed after unlinking it.
        if not journal.exists():
            json_write(journal, pending)
        if writing:
            write_partition(part, previous_image, previous["sha256"])
        json_write(STATE / "current.json", previous)
        pin("current", previous["system"])
        if previous_before:
            json_write(STATE / "previous.json", previous_before)
            pin("previous", previous_before["system"])
        else:
            (STATE / "previous.json").unlink(missing_ok=True)
            (ROOTS / "mobile-android-previous").unlink(missing_ok=True)
        journal.unlink()
        fsync_directory(STATE)
        raise
    finally:
        if not journal.exists():
            prune()


def locked_state():
    require(not STATE.is_symlink(), "Boot state directory must not be a symlink")
    STATE.mkdir(mode=0o700, parents=True, exist_ok=True)
    info = STATE.stat()
    require(
        info.st_uid == 0 and stat.S_IMODE(info.st_mode) == 0o700,
        "Boot state directory must be root-owned mode 0700",
    )
    lock = (STATE / ".lock").open("a")
    fcntl.flock(lock, fcntl.LOCK_EX)
    return lock


def install(system, policy, bootstrap=False):
    part = hardware_gate(policy)
    system, spec, metadata, initrd = load_system(system, policy, bootstrap)
    with locked_state():
        require(
            not (STATE / "transaction.json").exists(),
            "An interrupted boot transaction requires explicit recovery",
        )
        # The adopted image has no confirmed, bound predecessor. Refuse
        # before copying or retaining anything from the partition.
        require(
            not bootstrap or policy.get("maximumBootAttempts", 0) == 0,
            "Bootstrap requires automatic recovery disabled until the first bound boot is confirmed",
        )
        temporary = STATE / ".candidate.img"
        temporary.unlink(missing_ok=True)
        if bootstrap:
            if (STATE / "current.json").exists():
                current = json_read(STATE / "current.json")
                require(
                    not current["bound"] and current["system"] == system,
                    "Boot state is already initialized",
                )
            for link in (CURRENT_SYSTEM, BOOTED, PROFILE):
                require(
                    str(link.resolve()) == system,
                    "Bootstrap requires the unchanged running generation",
                )
            direct_copy(part, temporary)
            header = image_header(temporary, metadata)
            offset = PAGE
            for path, field in [
                (spec["kernel"], 8),
                (initrd, 16),
                (metadata["dtb"], 1648),
            ]:
                size = struct.unpack_from("<I", header, field)[0]
                payload_matches(temporary, offset, path, size)
                offset += (size + PAGE - 1) // PAGE * PAGE
            previous = {
                "system": system,
                "sha256": keep_image(temporary),
                "bound": False,
            }
            shutil.copyfile(record_image(previous), temporary)
            set_command(header, command_line(spec, system))
            with temporary.open("r+b") as stream:
                stream.write(header)
                stream.flush()
                os.fsync(stream.fileno())
        else:
            require(
                (STATE / "current.json").exists(),
                "Bootstrap the running boot image before normal rebuilds",
            )
            previous = json_read(STATE / "current.json")
            require(previous["bound"], "The current boot image is not generation-bound")
            render(system, spec, metadata, initrd, temporary)
        candidate = {"system": system, "sha256": keep_image(temporary), "bound": True}
        previous_before = (
            json_read(STATE / "previous.json")
            if (STATE / "previous.json").exists()
            else None
        )
        if candidate == previous and direct_hash(part) == previous["sha256"]:
            print("Matching generation is already installed; no partition write.")
            return
        retained_previous = previous
        if policy.get("maximumBootAttempts", 0):
            if boot_ready(previous):
                json_write(STATE / "confirmed.json", previous)
            confirmed = json_read(STATE / "confirmed.json")
            require(
                confirmed in [previous, previous_before],
                "The last confirmed generation is not retained",
            )
            bound_record(confirmed, policy)
            if candidate != confirmed:
                retained_previous = confirmed
            clear_trial()
        commit(part, candidate, previous, previous_before, retained_previous)
        print("Installed matching system and boot image: " + system)
        print("Durable boot SHA-256: " + candidate["sha256"])


def recover(policy):
    part = hardware_gate(policy)
    with locked_state():
        journal = STATE / "transaction.json"
        require(journal.exists(), "No interrupted boot transaction to recover")
        pending = json_read(journal)
        previous = pending["previous"]
        write_partition(part, record_image(previous), previous["sha256"])
        json_write(STATE / "current.json", previous)
        pin("current", previous["system"])
        if pending["previous_before"]:
            json_write(STATE / "previous.json", pending["previous_before"])
            pin("previous", pending["previous_before"]["system"])
        else:
            (STATE / "previous.json").unlink(missing_ok=True)
            (ROOTS / "mobile-android-previous").unlink(missing_ok=True)
        journal.unlink()
        fsync_directory(STATE)
        prune()
        print(
            "Previous boot image restored and direct-read verified; "
            "NixOS profile unchanged."
        )


def bound_record(record, policy):
    require(record["bound"], "Retained image is not generation-bound")
    image = record_image(record)
    header = image_header(image, policy)
    command = bytes(header[64:576] + header[608:1632]).split(b"\0", 1)[0]
    require(
        len(command) <= OEM_COMMAND_LINE_LIMIT,
        "Retained boot parameters exceed the 511-byte OEM command-line limit",
    )
    selectors = [
        p
        for p in command.decode("ascii").split()
        if p.startswith("mobile-nixos.generation=")
    ]
    require(
        selectors == ["mobile-nixos.generation=" + record["system"]],
        "Retained image selects a different generation",
    )
    return image, header


def generation_label(system):
    spec = json_read(Path(system) / "boot.json")["org.nixos.bootspec.v1"]
    numbers = []
    for path in Path("/nix/var/nix/profiles").glob("system-*-link"):
        match = re.fullmatch(r"system-([0-9]+)-link", path.name)
        if match and str(path.resolve()) == system:
            numbers.append(int(match[1]))
    label = "Generation " + str(max(numbers)) if numbers else "Retained generation"
    kernel = re.search(r"\(Linux ([^)]*)\)", spec["label"])
    return label + "\n" + ("Linux " + kernel[1] if kernel else spec["label"][:48])


def menu(system, output, policy):
    part = hardware_gate(policy, writing=False)
    require(SYSTEM.fullmatch(system), "Invalid default generation")
    with locked_state():
        require(not (STATE / "transaction.json").exists(), "Boot recovery is pending")
        current = json_read(STATE / "current.json")
        require(current["system"] == system, "Boot state differs from running image")
        bound_record(current, policy)
        require(
            direct_hash(part) == current["sha256"], "Boot partition differs from state"
        )
        choices = [{"id": system, "name": generation_label(system), "default": True}]
        previous_path = STATE / "previous.json"
        if previous_path.exists():
            previous = json_read(previous_path)
            if previous["system"] != system and previous["bound"]:
                bound_record(previous, policy)
                choices.append(
                    {
                        "id": previous["system"],
                        "name": generation_label(previous["system"]),
                        "restart": True,
                    }
                )
        marker = STATE / "selection-reboot.json"
        skip = marker.exists() and json_read(marker) == current
        if marker.exists():
            marker.unlink()
            fsync_directory(STATE)
        json_write(
            output,
            {"version": 1, "default": system, "choices": choices, "skipMenu": skip},
        )


def select(system, policy):
    part = hardware_gate(policy)
    with locked_state():
        select_retained(system, policy, part)


def select_retained(system, policy, part, automatic=False):
    """Select while the caller holds the boot state lock."""
    require(SYSTEM.fullmatch(system), "Invalid selected generation")
    require(not (STATE / "transaction.json").exists(), "Boot recovery is pending")
    current = json_read(STATE / "current.json")
    previous = json_read(STATE / "previous.json")
    require(
        system in [current["system"], previous["system"]],
        "Generation is not retained",
    )
    candidate = current if system == current["system"] else previous
    image, header = bound_record(candidate, policy)
    document = json_read(Path(system) / "boot.json")
    _, spec, metadata, initrd = load_system(system, policy, NAMESPACE not in document)
    offset = PAGE
    payloads = [(spec["kernel"], 8), (initrd, 16)]
    if NAMESPACE in document:
        payloads.append((metadata["dtb"], 1648))
    for path, field in payloads:
        size = struct.unpack_from("<I", header, field)[0]
        payload_matches(image, offset, path, size)
        offset += (size + PAGE - 1) // PAGE * PAGE
    if candidate == current:
        require(
            direct_hash(part) == current["sha256"],
            "Boot partition differs from state",
        )
        print("Selected generation is already installed; no partition write.")
        return
    marker = STATE / "selection-reboot.json"
    if not automatic:
        clear_trial()
    json_write(marker, candidate)
    try:
        commit(part, candidate, current, previous)
    except BaseException:
        marker.unlink(missing_ok=True)
        fsync_directory(STATE)
        raise
    print("Selected retained boot image: " + system)
    print("Reboot required; NixOS profile unchanged.")


def clear_trial():
    (STATE / "trial.json").unlink(missing_ok=True)
    fsync_directory(STATE)


def boot_identity():
    identity = BOOT_ID.read_text().strip()
    require(
        re.fullmatch(r"[0-9a-f]{8}(?:-[0-9a-f]{4}){3}-[0-9a-f]{12}", identity),
        "Invalid kernel boot identity",
    )
    return identity


def boot_ready(record):
    if not record["bound"]:
        return False
    system = record["system"]
    if str(BOOTED.resolve()) != system or str(CURRENT_SYSTEM.resolve()) != system:
        return False
    selectors = [
        p
        for p in CMDLINE.read_text().split()
        if p.startswith("mobile-nixos.generation=")
    ]
    if selectors != ["mobile-nixos.generation=" + system]:
        return False
    return (
        subprocess.run(
            ["systemctl", "is-active", "--quiet", "phosh"],
            timeout=15,
            check=False,
        ).returncode
        == 0
    )


def mark_good(policy):
    part = hardware_gate(policy, writing=False)
    with locked_state():
        require(not (STATE / "transaction.json").exists(), "Boot recovery is pending")
        current = json_read(STATE / "current.json")
        if not boot_ready(current):
            print("Installed image is not the ready booted system; no acknowledgement.")
            return
        bound_record(current, policy)
        require(
            direct_hash(part) == current["sha256"], "Boot partition differs from state"
        )
        json_write(STATE / "confirmed.json", current)
        json_write(
            STATE / "last-success.json", {"image": current, "bootId": boot_identity()}
        )
        clear_trial()
        print("Booted generation acknowledged: " + current["system"])


def begin_boot(system, output, policy):
    part = hardware_gate(policy, writing=False)
    limit = policy.get("maximumBootAttempts", 0)
    require(type(limit) is int and 0 <= limit <= 5, "Invalid boot attempt limit")
    with locked_state():
        require(not (STATE / "transaction.json").exists(), "Boot recovery is pending")
        current = json_read(STATE / "current.json")
        require(
            current["system"] == system, "Boot attempt differs from the installed image"
        )
        bound_record(current, policy)
        require(
            direct_hash(part) == current["sha256"], "Boot partition differs from state"
        )
        confirmed_path = STATE / "confirmed.json"
        confirmed = json_read(confirmed_path) if confirmed_path.exists() else None
        if not limit or current == confirmed:
            json_write(
                output,
                {"version": 1, "reboot": False, "confirmed": current == confirmed},
            )
            return
        previous = json_read(STATE / "previous.json")
        require(
            previous == confirmed,
            "No retained confirmed generation for automatic recovery",
        )
        bound_record(previous, policy)
        trial_path = STATE / "trial.json"
        trial = json_read(trial_path) if trial_path.exists() else None
        if trial is None or trial.get("candidate") != current:
            trial = {
                "version": 1,
                "candidate": current,
                "fallback": previous,
                "attempts": 0,
                "bootId": None,
                "fallbackAttempted": False,
            }
        require(
            trial.get("version") == 1 and trial.get("fallback") == previous,
            "Invalid boot trial identity",
        )
        attempts = trial.get("attempts")
        require(
            type(attempts) is int and 0 <= attempts <= 5, "Invalid boot trial count"
        )
        require(
            not trial.get("fallbackAttempted"),
            "Automatic fallback already attempted; explicit recovery required",
        )
        identity = boot_identity()
        if trial.get("bootId") == identity:
            json_write(output, {"version": 1, "reboot": False, "attempts": attempts})
            return
        if attempts >= limit:
            # Persist admission before any effect. A failed recovery is not retried
            # automatically or mistaken for a successful generation transition.
            trial["fallbackAttempted"] = True
            json_write(trial_path, trial)
            json_write(STATE / "last-failure.json", trial)
            # Keep the state lock from admission through the verified write.
            # Neither an acknowledgement nor another install can interleave.
            write_part = hardware_gate(policy)
            select_retained(previous["system"], policy, write_part, automatic=True)
            json_write(
                output, {"version": 1, "reboot": True, "generation": previous["system"]}
            )
            return
        else:
            trial.update(attempts=attempts + 1, bootId=identity, rebootRequested=False)
            json_write(trial_path, trial)
            json_write(
                output, {"version": 1, "reboot": False, "attempts": attempts + 1}
            )
            return


def check_boot(policy):
    part = hardware_gate(policy, writing=False)
    with locked_state():
        require(not (STATE / "transaction.json").exists(), "Boot recovery is pending")
        trial_path = STATE / "trial.json"
        if not trial_path.exists():
            return
        trial = json_read(trial_path)
        current = json_read(STATE / "current.json")
        if (
            trial.get("candidate") != current
            or str(BOOTED.resolve()) != current["system"]
        ):
            return
        if trial.get("bootId") != boot_identity() or trial.get("rebootRequested"):
            return
        confirmed_path = STATE / "confirmed.json"
        if confirmed_path.exists() and json_read(confirmed_path) == current:
            return
        bound_record(current, policy)
        require(
            direct_hash(part) == current["sha256"], "Boot partition differs from state"
        )
        require(
            not trial.get("fallbackAttempted"),
            "Failed fallback requires explicit recovery",
        )
        trial["rebootRequested"] = True
        json_write(trial_path, trial)
        print(
            "Boot acknowledgement deadline expired; requesting the next bounded attempt.",
            flush=True,
        )
        # Serialize acknowledgement with the irreversible reboot request. If
        # acknowledgement wins the lock, this path observes no pending trial.
        subprocess.run(["systemctl", "reboot"], check=True, timeout=20)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--policy", type=Path, default=Path("/etc/mobile-nixos/boot-policy.json")
    )
    sub = parser.add_subparsers(dest="action", required=True)
    for action in ["bootstrap", "install", "select"]:
        sub.add_parser(action).add_argument("system")
    menu_parser = sub.add_parser("menu")
    menu_parser.add_argument("system")
    menu_parser.add_argument("output", type=Path)
    render_parser = sub.add_parser("render")
    render_parser.add_argument("system")
    render_parser.add_argument("output", type=Path)
    render_parser.add_argument("--unbound", action="store_true")
    sub.add_parser("status")
    sub.add_parser("recover")
    sub.add_parser("mark-good")
    sub.add_parser("check-boot")
    attempt_parser = sub.add_parser("begin-boot")
    attempt_parser.add_argument("system")
    attempt_parser.add_argument("output", type=Path)
    args = parser.parse_args()
    policy = json_read(args.policy)
    if args.action == "render":
        system, spec, metadata, initrd = load_system(args.system, policy)
        render(system, spec, metadata, initrd, args.output, not args.unbound)
        print(file_hash(args.output))
    elif args.action == "status":
        print(
            json.dumps(
                {
                    name: json_read(STATE / (name + ".json"))
                    for name in [
                        "current",
                        "previous",
                        "transaction",
                        "confirmed",
                        "trial",
                        "last-success",
                        "last-failure",
                    ]
                    if (STATE / (name + ".json")).exists()
                },
                indent=2,
            )
        )
    elif args.action == "recover":
        recover(policy)
    elif args.action == "menu":
        menu(args.system, args.output, policy)
    elif args.action == "select":
        select(args.system, policy)
    elif args.action == "mark-good":
        mark_good(policy)
    elif args.action == "check-boot":
        check_boot(policy)
    elif args.action == "begin-boot":
        begin_boot(args.system, args.output, policy)
    else:
        install(args.system, policy, args.action == "bootstrap")


if __name__ == "__main__":

    def interrupted(signum, frame):
        raise BootError("Boot transaction interrupted by signal " + str(signum))

    signal.signal(signal.SIGTERM, interrupted)
    signal.signal(signal.SIGHUP, interrupted)
    try:
        main()
    except (
        BootError,
        OSError,
        ValueError,
        KeyError,
        subprocess.SubprocessError,
    ) as error:
        print("Boot installation refused: " + str(error), file=sys.stderr)
        sys.exit(1)

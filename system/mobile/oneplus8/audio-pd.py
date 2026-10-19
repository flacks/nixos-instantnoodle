"""Provision and verify the qualified OnePlus 8 AudioPD firmware tree."""

import argparse
import hashlib
import os
from pathlib import Path
import shutil
import stat
import struct


# The accepted factory version only. Different firmware needs qualification;
# a caller-provided checksum is not evidence of compatible DSP libraries.
FILES = {
    "acdb/adsp_avs_config.acdb": "6f8111f6894a4ec59450a3ca170dcace5043f5a5c63ecb11b567a74a9c42ec90",
    "dsp/adsp/fluence_voiceplus_module.so.1": "dc3d955dad316f6009512947f353be4b947aa32a26c8b8d25dd66bf1813370c2",
    "dsp/adsp/mmecns_module.so.1": "e1a9eeb1785937c4d2193f9b8692e57e9b6da81352d2ed38e84dcca727228527",
    "dsp/adsp/smecns_v2_module_fv9.so.1": "13576e78223d98ded47361f1bc656b6d9b48b918cf6b2912d726837f264d81f0",
}
DIRECTORIES = ("acdb", "dsp", "dsp/adsp")
MAX_SIZE = 4 * 1024 * 1024


def directory(path, private=False):
    info = path.lstat()
    if (
        not stat.S_ISDIR(info.st_mode)
        or info.st_uid != os.geteuid()
        or info.st_mode & (0o077 if private else 0o022)
    ):
        raise ValueError(
            "AudioPD directories must be real, protected root-owned directories"
        )


def read_firmware(root):
    directory(root)
    for name in DIRECTORIES:
        directory(root / name)
    result = {}
    for name, digest in FILES.items():
        with os.fdopen(
            os.open(root / name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK), "rb"
        ) as f:
            info = os.fstat(f.fileno())
            if (
                not stat.S_ISREG(info.st_mode)
                or info.st_uid != os.geteuid()
                or info.st_mode & 0o222
                or info.st_size > MAX_SIZE
            ):
                raise ValueError(
                    "AudioPD firmware must be bounded, read-only root-owned files"
                )
            data = f.read(MAX_SIZE + 1)
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(
                "AudioPD firmware does not match the qualified factory version"
            )
        result[name] = data
    return result


def check_state(state):
    directory(state.parent)
    directory(state, private=True)
    root = state / "root"
    read_firmware(root)
    # hexagonrpcd serves the root, so reject extra files and directory symlinks.
    expected = set(FILES) | set(DIRECTORIES)
    actual = {str(p.relative_to(root)) for p in root.rglob("*")}
    if actual != expected or {p.name for p in state.iterdir()} != {"root"}:
        raise ValueError("Unexpected files in the AudioPD firmware tree")


def provision(source, state):
    directory(state.parent)
    if state.exists() or state.is_symlink():
        raise FileExistsError("AudioPD state already exists; refusing to replace it")
    contents = read_firmware(source)
    staging = state.with_name(state.name + ".provisioning")
    staging.mkdir(mode=0o700)
    try:
        root = staging / "root"
        root.mkdir(mode=0o700)
        for name in DIRECTORIES:
            (root / name).mkdir(mode=0o700)
        for name, data in contents.items():
            with (root / name).open("xb") as f:
                os.fchmod(f.fileno(), 0o400)
                f.write(data)
                f.flush()
                os.fsync(f.fileno())
        check_state(staging)
        for path in (root / "dsp/adsp", root / "dsp", root / "acdb", root, staging):
            fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        # The exclusive staging directory serializes this provisioner.
        if state.exists() or state.is_symlink():
            raise FileExistsError("AudioPD state appeared during provisioning")
        staging.rename(state)
        fd = os.open(state.parent, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)
    finally:
        if staging.exists():
            shutil.rmtree(staging)


def cells(path):
    data = path.read_bytes()
    return struct.unpack(">" + "I" * (len(data) // 4), data)


def check_platform(sysfs=Path("/sys"), device=Path("/dev/fastrpc-adsp")):
    dt = sysfs / "firmware/devicetree/base"
    compatible = (dt / "compatible").read_bytes().split(b"\0")
    if b"oneplus,instantnoodle" not in compatible or b"qcom,sm8250" not in compatible:
        raise ValueError(
            "AudioPD configuration requires OnePlus 8 instantnoodle / SM8250"
        )
    heap = dt / "reserved-memory/adsp-rpc-remote-heap"
    domains = [
        p
        for p in (sysfs / "bus/rpmsg/devices").glob("*/of_node")
        if (p / "label").exists() and (p / "label").read_bytes() == b"adsp\0"
    ]
    if len(domains) != 1:
        raise ValueError("Expected exactly one ADSP FastRPC domain")
    adsp = domains[0]
    if (
        cells(heap / "size") != (0, 0x800000)
        or cells(heap / "alignment") != (0, 0x400000)
        or cells(adsp / "qcom,vmids") != (22, 37)
        or cells(adsp / "memory-region") != cells(heap / "phandle")
    ):
        raise ValueError("AudioPD reserved heap or VMID ownership is not configured")
    processors = [
        p.parent
        for p in (sysfs / "class/remoteproc").glob("*/name")
        if p.read_text().strip() == "adsp"
    ]
    if (
        len(processors) != 1
        or (processors[0] / "state").read_text().strip() != "running"
    ):
        raise ValueError("ADSP is not running")
    if not stat.S_ISCHR(device.stat().st_mode):
        raise ValueError("ADSP FastRPC device is unavailable")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("operation", choices=("provision", "check"))
    parser.add_argument(
        "--state", type=Path, default=Path("/var/lib/oneplus8-audio-pd")
    )
    parser.add_argument("--source", type=Path)
    args = parser.parse_args()
    if os.geteuid() != 0:
        parser.error("Run as root on the phone")
    if args.state.parent != Path("/var/lib") or args.state.name in ("", ".", ".."):
        parser.error("State must be a directory directly under /var/lib")
    os.umask(0o077)
    check_platform()
    if args.operation == "provision":
        if args.source is None:
            parser.error(
                "Provisioning requires --source with the preserved firmware root"
            )
        provision(args.source, args.state)
    else:
        check_state(args.state)
    print("AudioPD firmware and platform checks passed")


if __name__ == "__main__":
    main()

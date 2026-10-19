"""Import only catalogue-pinned generic firmware; never export device state."""
import argparse
import ctypes
import errno
import hashlib
import json
import os
from pathlib import Path
import re
import resource
import stat
import subprocess
import tempfile


class FirmwareError(RuntimeError):
    pass


def regular(path):
    try:
        return stat.S_ISREG(path.lstat().st_mode)
    except OSError:
        return False


class DirectorySource:
    def __init__(self, path):
        self.path = Path(path)

    def read(self, name, size):
        try:
            directory = os.open(self.path, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
            try:
                fd = os.open(name, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK, dir_fd=directory)
            finally:
                os.close(directory)
            with os.fdopen(fd, "rb") as stream:
                info = os.fstat(stream.fileno())
                if not stat.S_ISREG(info.st_mode) or info.st_size != size:
                    raise FirmwareError("Unexpected firmware type or size: " + name)
                data = stream.read(size + 1)
                if os.fstat(stream.fileno()).st_size != size:
                    raise FirmwareError("Firmware changed during import: " + name)
                return data
        except OSError as error:
            raise FirmwareError("Cannot read regular firmware: " + name) from error


class FatImageSource:
    def __init__(self, image, directory):
        self.image = Path(image)
        self.directory = directory

    def read(self, name, size):
        if not regular(self.image):
            raise FirmwareError("Expected a regular, read-only source image")
        # mtype reads one allowlisted FAT member to stdout. No mount, recursive
        # extraction, EFS access or image write command is used.
        def limits():
            resource.setrlimit(resource.RLIMIT_FSIZE, (size + 1, size + 1))
            resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

        with tempfile.TemporaryFile() as output:
            process = subprocess.run(
                ["mtype", "-i", str(self.image), "::" + self.directory + "/" + name],
                stdout=output, stderr=subprocess.DEVNULL, timeout=30, preexec_fn=limits,
            )
            output.seek(0)
            data = output.read(size + 1)
            if process.returncode != 0 or len(data) != size:
                raise FirmwareError("Cannot read image member: " + name)
            return data


def catalogue_files(catalogue):
    if catalogue.get("schema") != 1 or catalogue.get("compatible") != "oneplus,instantnoodle":
        raise FirmwareError("Unsupported catalogue")
    groups = catalogue.get("groups", {})
    if set(groups) != {"modem", "runtime", "sensors"}:
        raise FirmwareError("Incomplete firmware catalogue")
    for group, metadata in groups.items():
        for name, identity in metadata["files"].items():
            if (not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9_.-]*", name)
                    or name.lower().startswith(("efs", "modemst", "persist", "fsg", "fsc", "qcn", "nv"))
                    or type(identity.get("size")) is not int
                    or not 0 < identity["size"] <= 128 * 1024 * 1024
                    or not re.fullmatch(r"[0-9a-f]{64}", identity.get("sha256", ""))):
                raise FirmwareError("Invalid firmware allowlist")
            yield group, name, identity


def checked_data(source, name, identity):
    data = source.read(name, identity["size"])
    if len(data) != identity["size"] or hashlib.sha256(data).hexdigest() != identity["sha256"]:
        raise FirmwareError("Firmware content does not match the supported catalogue: " + name)
    return data


def document(catalogue):
    return (json.dumps(catalogue, indent=2, sort_keys=True) + "\n").encode()


def write(path, data):
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL | os.O_NOFOLLOW, 0o600)
    with os.fdopen(fd, "wb") as stream:
        stream.write(data)
        stream.flush()
        os.fsync(stream.fileno())


def publish(source, destination):
    # Linux renameat2 keeps publication atomic without replacing an existing
    # operator directory, even if another process creates it during import.
    libc = ctypes.CDLL(None, use_errno=True)
    rename = getattr(libc, "renameat2", None)
    if rename is None:
        raise FirmwareError("Atomic no-replace publication requires Linux renameat2")
    rename.argtypes = [ctypes.c_int, ctypes.c_char_p, ctypes.c_int, ctypes.c_char_p, ctypes.c_uint]
    rename.restype = ctypes.c_int
    if rename(-100, os.fsencode(source), -100, os.fsencode(destination), 1) != 0:
        code = ctypes.get_errno()
        raise FirmwareError("Output already exists" if code == errno.EEXIST else "Cannot publish firmware bundle")
    fd = os.open(destination.parent, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def import_sources(sources, output, catalogue):
    output = Path(output)
    entries = list(catalogue_files(catalogue))
    if output.exists() or output.is_symlink():
        raise FirmwareError("Output already exists")
    with tempfile.TemporaryDirectory(prefix=".instantnoodle-firmware-", dir=output.parent) as temporary:
        stage = Path(temporary) / "bundle"
        stage.mkdir(mode=0o700)
        for group in catalogue["groups"]:
            (stage / group).mkdir(mode=0o700)
        for group, name, identity in entries:
            write(stage / group / name, checked_data(sources[group], name, identity))
        write(stage / "manifest.json", document(catalogue))
        verify_bundle(stage, catalogue)
        for directory in [*(stage / g for g in catalogue["groups"]), stage]:
            fd = os.open(directory, os.O_RDONLY | os.O_DIRECTORY)
            try:
                os.fsync(fd)
            finally:
                os.close(fd)
        publish(stage, output)


def verify_bundle(root, catalogue):
    root = Path(root)
    entries = list(catalogue_files(catalogue))
    if not stat.S_ISDIR(root.lstat().st_mode):
        raise FirmwareError("Bundle root must be a directory without symlinks")
    expected = {"manifest.json", *catalogue["groups"], *(g + "/" + n for g, n, _ in entries)}
    actual = {str(path.relative_to(root)) for path in root.rglob("*")}
    if actual != expected:
        raise FirmwareError("Bundle contains missing or unapproved files")
    manifest = root / "manifest.json"
    if not regular(manifest) or manifest.read_bytes() != document(catalogue):
        raise FirmwareError("Bundle manifest does not match the supported catalogue")
    for group, name, identity in entries:
        checked_data(DirectorySource(root / group), name, identity)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    extract = commands.add_parser("extract", help="Copy verified generic firmware into a new private bundle")
    modem = extract.add_mutually_exclusive_group(required=True)
    modem.add_argument("--modem-dir", type=Path)
    modem.add_argument("--modem-image", type=Path)
    sensors = extract.add_mutually_exclusive_group(required=True)
    sensors.add_argument("--sensors-dir", type=Path)
    sensors.add_argument("--sensors-image", type=Path)
    extract.add_argument("--runtime-dir", required=True, type=Path)
    extract.add_argument("--output", required=True, type=Path)
    verify = commands.add_parser("verify", help="Verify an existing bundle against the pinned catalogue")
    verify.add_argument("bundle", type=Path)
    args = parser.parse_args()
    catalogue = json.loads(Path(__file__).with_name("catalogue.json").read_text())
    try:
        if args.command == "extract":
            sources = {
                "modem": DirectorySource(args.modem_dir) if args.modem_dir else FatImageSource(args.modem_image, "/image/sdx55m"),
                "runtime": DirectorySource(args.runtime_dir),
                "sensors": DirectorySource(args.sensors_dir) if args.sensors_dir else FatImageSource(args.sensors_image, "/image"),
            }
            import_sources(sources, args.output, catalogue)
        else:
            verify_bundle(args.bundle, catalogue)
        print(json.dumps({"phase": "verified", "files": sum(len(g["files"]) for g in catalogue["groups"].values())}))
    except (FirmwareError, OSError, subprocess.SubprocessError) as error:
        print(json.dumps({"phase": "failed", "error": str(error) if isinstance(error, FirmwareError) else type(error).__name__}))
        return 1
    return 0


if __name__ == "__main__":
    raise SystemExit(main())

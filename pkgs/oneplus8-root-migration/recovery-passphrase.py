#!/usr/bin/env -S python3 -I
"""Enroll a user-entered fallback in a free LUKS2 slot; never remove a slot."""

import argparse
import ctypes
import fcntl
import json
import os
import resource
import shutil
import stat
import subprocess
import sys
import uuid
from pathlib import Path


class EnrollmentError(Exception):
    pass


def command(arguments, *, pass_fds=(), capture=False):
    result = subprocess.run(
        arguments,
        pass_fds=pass_fds,
        capture_output=capture,
        text=capture,
        timeout=300,
        check=False,
    )
    if result.returncode:
        raise EnrollmentError(
            "cryptsetup operation failed; existing slots are retained"
        )
    return result.stdout if capture else None


def enroll(
    device, expected_uuid, expected_slots, backup_directory, existing_key_fd=None
):
    if os.geteuid() != 0:
        raise EnrollmentError("root is required")
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    if ctypes.CDLL(None).prctl(4, 0, 0, 0, 0) != 0:
        raise EnrollmentError("cannot disable core dumping")
    os.umask(0o077)
    # cryptsetup owns the hidden prompts. Python never reads the new password.
    with open("/dev/tty", "rb", buffering=0) as tty:
        if not os.isatty(tty.fileno()) or not os.isatty(0):
            raise EnrollmentError("an interactive terminal is required")
    if not device.is_absolute() or not backup_directory.is_absolute():
        raise EnrollmentError("device and backup paths must be absolute")
    expected_uuid = str(uuid.UUID(expected_uuid))
    cryptsetup = shutil.which("cryptsetup")
    if not cryptsetup:
        raise EnrollmentError("cryptsetup is unavailable")
    key_arguments = []
    inherited = []
    if existing_key_fd is not None:
        # A sealed anonymous memfd can be reopened for independent checks.
        # Pipes cannot be replayed; persistent plaintext key files are refused.
        required = (
            fcntl.F_SEAL_SEAL
            | fcntl.F_SEAL_WRITE
            | fcntl.F_SEAL_GROW
            | fcntl.F_SEAL_SHRINK
        )
        st = os.fstat(existing_key_fd)
        if (
            not stat.S_ISREG(st.st_mode)
            or not 1 <= st.st_size <= 4096
            or not os.readlink(f"/proc/self/fd/{existing_key_fd}").startswith("/memfd:")
            or fcntl.fcntl(existing_key_fd, fcntl.F_GET_SEALS) & required != required
        ):
            raise EnrollmentError(
                "existing key descriptor must be a sealed anonymous memfd"
            )
        key_arguments = ["--key-file", f"/proc/self/fd/{existing_key_fd}"]
        inherited.append(existing_key_fd)
    # Resolve a /dev/disk symlink once, then pin the opened object for all steps.
    descriptor = os.open(
        device.resolve(strict=True), os.O_RDWR | os.O_CLOEXEC | os.O_NOFOLLOW
    )
    try:
        st = os.fstat(descriptor)
        if not (stat.S_ISREG(st.st_mode) or stat.S_ISBLK(st.st_mode)):
            raise EnrollmentError("device must be a regular image or block device")
        # cryptsetup takes its own metadata locks. Locking this same object here
        # would deadlock its independently reopened /proc/self/fd path.
        inherited.append(descriptor)
        source = f"/proc/self/fd/{descriptor}"

        def run(*args, capture=False):
            return command(
                [cryptsetup, *args], pass_fds=tuple(inherited), capture=capture
            )

        def metadata():
            if run("luksUUID", source, capture=True).strip() != expected_uuid:
                raise EnrollmentError(
                    "LUKS UUID does not match the installation manifest"
                )
            return json.loads(
                run("luksDump", "--dump-json-metadata", source, capture=True)
            )

        before = metadata()
        slots = {int(slot) for slot in before["keyslots"]}
        if slots != expected_slots or not slots:
            raise EnrollmentError(
                "LUKS keyslots do not match the installation manifest"
            )
        new_slot = next((slot for slot in range(32) if slot not in slots), None)
        if new_slot is None:
            raise EnrollmentError("no free LUKS2 keyslot")
        run("open", "--test-passphrase", *key_arguments, source)
        parent = backup_directory.parent
        parent_st = parent.lstat()
        if (
            not stat.S_ISDIR(parent_st.st_mode)
            or parent_st.st_uid != 0
            or stat.S_IMODE(parent_st.st_mode) != 0o700
        ):
            raise EnrollmentError(
                "header backup parent must be a root-owned private directory"
            )
        # A new directory avoids overwriting any prior recovery header.
        backup_directory.mkdir(mode=0o700)
        run(
            "luksHeaderBackup",
            source,
            "--header-backup-file",
            str(backup_directory / "before.luks"),
        )
        if metadata() != before:
            raise EnrollmentError("LUKS metadata changed during preflight")
        print(
            f"Adding recovery password in slot {new_slot}; existing slots will be kept.",
            file=sys.stderr,
        )
        run(
            "luksAddKey",
            source,
            *key_arguments,
            "--new-key-slot",
            str(new_slot),
            "--verify-passphrase",
            "--pbkdf",
            "argon2id",
            "--iter-time",
            "2000",
            "--pbkdf-memory",
            "262144",
            "--pbkdf-parallel",
            "2",
        )
        after = metadata()
        if (
            set(after["keyslots"]) != set(before["keyslots"]) | {str(new_slot)}
            or any(
                after["keyslots"][slot] != value
                for slot, value in before["keyslots"].items()
            )
            or after["segments"] != before["segments"]
            or after["tokens"] != before["tokens"]
        ):
            raise EnrollmentError(
                "unexpected keyslot metadata; inspect the retained headers"
            )
        run(
            "luksHeaderBackup",
            source,
            "--header-backup-file",
            str(backup_directory / "after.luks"),
        )
        for path in backup_directory.iterdir():
            with path.open("rb") as header:
                os.fsync(header.fileno())
        directory_fd = os.open(backup_directory, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory_fd)
        finally:
            os.close(directory_fd)
        print(
            "Re-enter the new password to verify independent recovery.", file=sys.stderr
        )
        # Explicit slot selection prevents a token/Keymaster path from masking failure.
        run("open", "--test-passphrase", "--key-slot", str(new_slot), source)
        if existing_key_fd is not None:
            run("open", "--test-passphrase", *key_arguments, source)
        return {
            "phase": "independent_password_verified",
            "password_slot": new_slot,
            "preserved_slots": sorted(slots),
            "bootloader_modified": False,
        }
    finally:
        os.close(descriptor)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device", type=Path, required=True)
    parser.add_argument(
        "--uuid",
        required=True,
        help="expected LUKS UUID from the installation manifest",
    )
    parser.add_argument(
        "--expected-slots", required=True, help="comma-separated occupied slots"
    )
    parser.add_argument(
        "--backup-directory",
        type=Path,
        required=True,
        help="new directory under a private root-owned parent",
    )
    parser.add_argument(
        "--existing-key-fd",
        type=int,
        help="inherited sealed memfd containing an existing credential",
    )
    args = parser.parse_args()
    try:
        slots = {int(value) for value in args.expected_slots.split(",")}
        if not slots or not slots <= set(range(32)):
            raise EnrollmentError("invalid expected slots")
        result = enroll(
            args.device, args.uuid, slots, args.backup_directory, args.existing_key_fd
        )
    except (EnrollmentError, OSError, ValueError, subprocess.TimeoutExpired):
        print(
            "Enrollment incomplete. No slot was removed; retain backups and inspect before retrying.",
            file=sys.stderr,
        )
        return 1
    print(json.dumps(result))
    return 0


if __name__ == "__main__":
    sys.exit(main())

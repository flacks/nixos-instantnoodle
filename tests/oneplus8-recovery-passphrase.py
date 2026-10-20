#!/usr/bin/env python3
"""Exercise private prompts and independent keyslots on disposable LUKS images."""

import fcntl
import json
import os
import pty
import select
import shutil
import signal
import subprocess
import sys
import tempfile
import time
import unittest
import uuid
from pathlib import Path

SCRIPT = Path(os.environ["ONEPLUS8_MIGRATION_WORKERS"]) / "recovery-passphrase.py"

LAUNCHER = SCRIPT.with_name("current-password.py")


def memory_key(value, *, sealed=True):
    descriptor = os.memfd_create("disposable-luks-key", os.MFD_ALLOW_SEALING)
    os.write(descriptor, value)
    os.lseek(descriptor, 0, os.SEEK_SET)
    if sealed:
        fcntl.fcntl(
            descriptor,
            fcntl.F_ADD_SEALS,
            fcntl.F_SEAL_SEAL
            | fcntl.F_SEAL_WRITE
            | fcntl.F_SEAL_GROW
            | fcntl.F_SEAL_SHRINK,
        )
    return descriptor


@unittest.skipUnless(
    os.geteuid() == 0 and shutil.which("cryptsetup"), "root and cryptsetup required"
)
class RecoveryPasswordTest(unittest.TestCase):
    def setUp(self):
        self.directory = tempfile.TemporaryDirectory(
            prefix="oneplus8-password-test-", dir="/dev/shm"
        )
        self.base = Path(self.directory.name)
        self.device = self.base / "disposable.luks"
        with self.device.open("wb") as image:
            image.truncate(32 * 1024**2)
        self.identifier = str(uuid.uuid4())
        self.key = os.urandom(32)
        self.descriptor = memory_key(self.key)
        self.crypto(
            "luksFormat",
            "--batch-mode",
            "--type",
            "luks2",
            "--uuid",
            self.identifier,
            "--pbkdf",
            "pbkdf2",
            "--iter-time",
            "10",
            "--key-file",
            f"/proc/self/fd/{self.descriptor}",
            str(self.device),
        )
        second = memory_key(os.urandom(32))
        try:
            self.crypto(
                "luksAddKey",
                "--key-file",
                f"/proc/self/fd/{self.descriptor}",
                "--new-key-slot",
                "1",
                "--pbkdf",
                "pbkdf2",
                "--iter-time",
                "10",
                str(self.device),
                f"/proc/self/fd/{second}",
                extra_fds=(second,),
            )
        finally:
            os.close(second)
        self.before = self.metadata()

    def tearDown(self):
        os.close(self.descriptor)
        self.directory.cleanup()

    def crypto(self, *args, extra_fds=()):
        return subprocess.check_output(
            ["cryptsetup", *args],
            stderr=subprocess.PIPE,
            pass_fds=(self.descriptor, *extra_fds),
        )

    def metadata(self):
        return json.loads(
            self.crypto("luksDump", "--dump-json-metadata", str(self.device))
        )

    def arguments(self, *, identifier=None, slots="0,1"):
        return [
            sys.executable,
            "-I",
            str(SCRIPT),
            "--device",
            str(self.device),
            "--uuid",
            identifier or self.identifier,
            "--expected-slots",
            slots,
            "--backup-directory",
            str(self.base / "headers"),
            "--existing-key-fd",
            str(self.descriptor),
        ]

    def terminal(self, args, password=None):
        child, terminal = pty.fork()
        if child == 0:
            os.set_inheritable(self.descriptor, True)
            os.environ["LC_ALL"] = "C"
            os.execv(sys.executable, args)
        output = bytearray()
        responded = 0
        deadline = time.monotonic() + 90
        try:
            while time.monotonic() < deadline:
                ready, _, _ = select.select([terminal], [], [], 0.2)
                if ready:
                    try:
                        data = os.read(terminal, 8192)
                    except OSError:
                        _, status = os.waitpid(child, 0)
                        child = 0
                        return (
                            os.waitstatus_to_exitcode(status),
                            bytes(output),
                            responded,
                        )
                    if not data:
                        break
                    output.extend(data)
                    # Three hidden prompts: new password, confirmation, independent check.
                    prompts = (
                        output.count(b"Enter new passphrase")
                        + output.count(b"Verify passphrase")
                        + output.count(b"Enter passphrase for")
                    )
                    if password is not None and prompts > responded:
                        answer = (
                            password[responded]
                            if isinstance(password, list)
                            else password
                        )
                        os.write(terminal, answer + b"\n")
                        responded += 1
                done, status = os.waitpid(child, os.WNOHANG)
                if done:
                    child = 0
                    return os.waitstatus_to_exitcode(status), bytes(output), responded
            if child:
                done, status = os.waitpid(child, os.WNOHANG)
                if not done:
                    os.kill(child, signal.SIGKILL)
                    os.waitpid(child, 0)
                    child = 0
                    self.fail("private prompt fixture timed out")
                child = 0
                return os.waitstatus_to_exitcode(status), bytes(output), responded
        finally:
            os.close(terminal)
            if child:
                os.kill(child, signal.SIGKILL)
                os.waitpid(child, 0)

    def test_password_has_independent_slot_and_private_prompts(self):
        password = ("fixture " + uuid.uuid4().hex + " $() ` ; café").encode()
        code, output, prompts = self.terminal(self.arguments(), password)
        self.assertEqual(code, 0, output.decode(errors="replace"))
        self.assertEqual(prompts, 3)
        self.assertNotIn(password, output)
        after = self.metadata()
        self.assertEqual(set(after["keyslots"]), {"0", "1", "2"})
        for slot, value in self.before["keyslots"].items():
            self.assertEqual(after["keyslots"][slot], value)
        self.assertEqual(after["keyslots"]["2"]["kdf"]["type"], "argon2id")
        fd = memory_key(password)
        try:
            # Existing key and new password each work in their explicit slot.
            for slot, key_fd in [(0, self.descriptor), (2, fd)]:
                self.crypto(
                    "open",
                    "--test-passphrase",
                    "--key-slot",
                    str(slot),
                    "--key-file",
                    f"/proc/self/fd/{key_fd}",
                    str(self.device),
                    extra_fds=(fd,),
                )
        finally:
            os.close(fd)
        for name, slots in [
            ("before.luks", {"0", "1"}),
            ("after.luks", {"0", "1", "2"}),
        ]:
            path = self.base / "headers" / name
            self.assertIn(path.stat().st_mode & 0o777, (0o400, 0o600))
            self.assertEqual(
                set(
                    json.loads(
                        self.crypto("luksDump", "--dump-json-metadata", str(path))
                    )["keyslots"]
                ),
                slots,
            )

    def test_wrong_uuid_is_rejected_before_backup_or_mutation(self):
        code, _, _ = self.terminal(self.arguments(identifier=str(uuid.uuid4())))
        self.assertEqual(code, 1)
        self.assertEqual(self.metadata(), self.before)
        self.assertFalse((self.base / "headers").exists())

    def test_stale_slots_are_rejected_without_mutation(self):
        code, _, _ = self.terminal(self.arguments(slots="0"))
        self.assertEqual(code, 1)
        self.assertEqual(self.metadata(), self.before)

    def test_noninteractive_run_cannot_enroll(self):
        result = subprocess.run(
            self.arguments(),
            stdin=subprocess.DEVNULL,
            capture_output=True,
            pass_fds=(self.descriptor,),
            check=False,
        )
        self.assertEqual(result.returncode, 1)
        self.assertEqual(self.metadata(), self.before)

    def test_unsealed_key_is_rejected(self):
        os.close(self.descriptor)
        self.descriptor = memory_key(self.key, sealed=False)
        code, _, _ = self.terminal(self.arguments())
        self.assertEqual(code, 1)
        self.assertEqual(self.metadata(), self.before)

    def test_header_backup_is_never_overwritten(self):
        backup = self.base / "headers"
        backup.mkdir(mode=0o700)
        marker = backup / "before.luks"
        marker.write_bytes(b"retained backup fixture")
        code, output, _ = self.terminal(self.arguments())
        self.assertEqual(code, 1, output.decode(errors="replace"))
        self.assertEqual(marker.read_bytes(), b"retained backup fixture")
        self.assertEqual(self.metadata(), self.before)

    def test_wrong_existing_credential_cannot_mutate_header(self):
        os.close(self.descriptor)
        self.descriptor = memory_key(os.urandom(32))
        code, output, _ = self.terminal(self.arguments())
        self.assertEqual(code, 1, output.decode(errors="replace"))
        self.assertEqual(self.metadata(), self.before)
        self.assertFalse((self.base / "headers").exists())

    def dual_arguments(self):
        driver = self.base / "driver.py"
        driver.write_text(
            "import json,runpy\nfrom pathlib import Path\n"
            f"m=runpy.run_path({str(LAUNCHER)!r})\n"
            "f=m['enroll_passwords']\n"
            f"f.__globals__['DIRECTORY']=Path({str(self.base)!r})\n"
            f"result=f(Path({str(self.device)!r}), "
            f"{{'password_count':2,'image':{{'luks_uuid':{self.identifier!r}}}}}, "
            f"Path({str(SCRIPT)!r}), {self.descriptor})\n"
            "print(json.dumps(result))\n"
        )
        return [sys.executable, "-I", str(driver)]

    def test_two_passwords_independently_unlock_and_preserve_existing_slots(self):
        passwords = [
            ("first " + uuid.uuid4().hex).encode(),
            ("second " + uuid.uuid4().hex).encode(),
        ]
        answers = [passwords[0]] * 3 + [passwords[1]] * 3
        code, output, prompts = self.terminal(self.dual_arguments(), answers)
        self.assertEqual(code, 0, output.decode(errors="replace"))
        self.assertEqual(prompts, 6)
        after = self.metadata()
        self.assertEqual(set(after["keyslots"]), {"0", "1", "2", "3"})
        for slot, value in self.before["keyslots"].items():
            self.assertEqual(after["keyslots"][slot], value)
        self.assertEqual(after["segments"], self.before["segments"])
        self.assertEqual(after["tokens"], self.before["tokens"])
        for slot, password in zip((2, 3), passwords, strict=True):
            self.assertNotIn(password, output)
            descriptor = memory_key(password)
            try:
                self.crypto(
                    "open",
                    "--test-passphrase",
                    "--key-slot",
                    str(slot),
                    "--key-file",
                    f"/proc/self/fd/{descriptor}",
                    str(self.device),
                    extra_fds=(descriptor,),
                )
            finally:
                os.close(descriptor)
        result = json.loads((self.base / "result.json").read_text())
        self.assertEqual(result["password_slots"], [2, 3])
        self.assertEqual(result["phase"], "independent_passwords_verified")

    def test_second_password_failure_keeps_verified_first_password(self):
        first = ("first " + uuid.uuid4().hex).encode()
        code, output, _ = self.terminal(
            self.dual_arguments(), [first] * 3 + [b"second", b"does not match"]
        )
        self.assertNotEqual(code, 0)
        self.assertNotIn(first, output)
        self.assertEqual(set(self.metadata()["keyslots"]), {"0", "1", "2"})
        self.assertEqual(
            json.loads((self.base / "result-1.json").read_text())["phase"],
            "independent_password_verified",
        )
        self.assertFalse((self.base / "result-2.json").exists())
        self.assertFalse((self.base / "result.json").exists())
        descriptor = memory_key(first)
        try:
            self.crypto(
                "open",
                "--test-passphrase",
                "--key-slot",
                "2",
                "--key-file",
                f"/proc/self/fd/{descriptor}",
                str(self.device),
                extra_fds=(descriptor,),
            )
        finally:
            os.close(descriptor)


if __name__ == "__main__":
    unittest.main()

"""Boot attempts and recovery using real images and a file-backed partition.

Only hardware/OS boundaries are substituted. Rendering, image validation,
transaction persistence, pruning and trial control flow use production code.
"""

import contextlib
import io
import shutil
import struct
import subprocess
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch


class BootTrialTests(unittest.TestCase):
    def setUp(self):
        source = Path(__file__).with_name("boot.py")
        self.boot = types.ModuleType("boot_fixture")
        exec(compile(source.read_text(), str(source), "exec"), self.boot.__dict__)
        self.scratch = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.scratch.cleanup)
        self.root = Path(self.scratch.name)
        self.boot.LIMIT = 4 * self.boot.PAGE
        self.boot.STATE = self.root / "state"
        self.boot.ROOTS = self.root / "roots"
        self.boot.STATE.mkdir()
        self.boot.ROOTS.mkdir()
        self.boot.BOOT_ID = self.root / "boot-id"
        self.boot.BOOT_ID.write_text("00000000-0000-0000-0000-000000000001")
        self.boot.BOOTED = self.root / "booted"
        self.boot.CURRENT_SYSTEM = self.root / "running"
        self.boot.PROFILE = self.root / "profile"
        self.boot.direct_copy = shutil.copyfile
        self.boot.CMDLINE = self.root / "cmdline"
        self.part = self.root / "partition"
        self.policy = {
            "maximumBootAttempts": 2,
            "header": {
                "header_version": "2",
                "dt": None,
                "dtb_offset": "0x0",
                "flash": {
                    "offset_base": "0x0",
                    "offset_kernel": "0x0",
                    "offset_ramdisk": "0x0",
                    "offset_tags": "0x0",
                    "pagesize": "0x1000",
                },
            },
        }
        self.systems = {}
        self.writes = []
        self.commands = []
        self.locked = False
        self.phosh_ready = True
        self.boot.hardware_gate = lambda policy, writing=True: self.part
        self.boot.locked_state = self.state_lock
        self.boot.direct_hash = self.boot.file_hash
        self.boot.write_partition = self.write_partition
        self.boot.load_system = self.load_system
        original_read = self.boot.json_read

        def read(path):
            if str(path.parent) in self.systems and path.name == "boot.json":
                return {self.boot.NAMESPACE: self.policy}
            return original_read(path)

        self.boot.json_read = read
        patcher = patch.object(self.boot.subprocess, "run", self.run_command)
        patcher.start()
        self.addCleanup(patcher.stop)
        self.old = self.image(1)
        self.new = self.image(2)
        self.seed(self.new, self.old, self.old)
        self.output = self.root / "attempt.json"

    @contextlib.contextmanager
    def state_lock(self):
        self.assertFalse(self.locked, "Recursive boot-state lock")
        self.locked = True
        try:
            yield
        finally:
            self.locked = False

    def run_command(self, command, **kwargs):
        self.commands.append(command)
        if command == ["systemctl", "reboot"]:
            self.assertTrue(self.locked, "Reboot escaped acknowledgement lock")
        return subprocess.CompletedProcess(command, 0 if self.phosh_ready else 1)

    def write_partition(self, part, image, expected):
        self.assertTrue(self.locked, "Partition write escaped boot-state lock")
        self.assertEqual(self.boot.file_hash(image), expected)
        self.writes.append(expected)
        shutil.copyfile(image, part)
        self.assertEqual(self.boot.file_hash(part), expected)

    def image(self, number):
        system = "/nix/store/" + str(number) * 32 + "-nixos-system-phone-test"
        kernel = self.root / f"kernel-{number}"
        initrd = self.root / f"initrd-{number}"
        dtb = self.root / f"dtb-{number}"
        kernel.write_bytes(b"kernel" + bytes([number]))
        initrd.write_bytes(b"initrd" + bytes([number]))
        dtb.write_bytes(struct.pack(">II", 0xD00DFEED, 8))
        spec = {"kernel": str(kernel), "kernelParams": ["quiet"]}
        metadata = {**self.policy, "dtb": str(dtb)}
        self.systems[system] = (system, spec, metadata, str(initrd))
        temporary = self.boot.STATE / ".fixture.img"
        self.boot.render(system, spec, metadata, initrd, temporary)
        return {
            "system": system,
            "sha256": self.boot.keep_image(temporary),
            "bound": True,
        }

    def load_system(self, system, policy, bootstrap=False):
        return self.systems[system]

    def state(self, name):
        return self.boot.json_read(self.boot.STATE / (name + ".json"))

    def seed(self, current, previous, confirmed):
        shutil.copyfile(self.boot.record_image(current), self.part)
        for name, record in [
            ("current", current),
            ("previous", previous),
            ("confirmed", confirmed),
        ]:
            self.boot.json_write(self.boot.STATE / (name + ".json"), record)
        self.running(current)

    def running(self, record):
        for path in [self.boot.BOOTED, self.boot.CURRENT_SYSTEM]:
            path.unlink(missing_ok=True)
            path.symlink_to(record["system"])
        self.boot.CMDLINE.write_text("mobile-nixos.generation=" + record["system"])

    def next_boot(self, number):
        self.boot.BOOT_ID.write_text(f"00000000-0000-0000-0000-{number:012x}")

    def begin(self):
        self.boot.begin_boot(self.new["system"], self.output, self.policy)
        return self.boot.json_read(self.output)

    def test_first_adoption_needs_a_policy_without_automatic_fallback(self):
        for name in ("current", "previous", "confirmed"):
            (self.boot.STATE / (name + ".json")).unlink()
        self.boot.PROFILE.symlink_to(self.new["system"])
        before = set(self.boot.STATE.iterdir())
        with self.assertRaisesRegex(self.boot.BootError, "automatic recovery disabled"):
            self.boot.install(self.new["system"], self.policy, bootstrap=True)
        self.assertEqual(self.writes, [])
        self.assertEqual(set(self.boot.STATE.iterdir()), before)
        self.assertEqual(self.boot.file_hash(self.part), self.new["sha256"])

    def test_adoption_and_confirmation_from_an_empty_boot_history(self):
        for path in self.boot.STATE.iterdir():
            path.unlink()
        system = self.new["system"]
        policy = dict(self.policy, maximumBootAttempts=0)
        self.boot.PROFILE.symlink_to(system)
        self.part.unlink()
        self.boot.render(*self.systems[system], self.part, bound=False)
        original = self.boot.file_hash(self.part)
        self.boot.CMDLINE.write_text("quiet")
        self.boot.install(system, policy, bootstrap=True)
        self.assertEqual(self.writes, [self.new["sha256"]])
        self.assertEqual(
            self.state("previous"),
            {"system": system, "bound": False, "sha256": original},
        )
        self.assertEqual(self.state("current"), self.new)
        self.boot.mark_good(policy)
        self.assertFalse((self.boot.STATE / "confirmed.json").exists())
        self.next_boot(2)
        self.running(self.new)
        self.boot.mark_good(policy)
        self.assertEqual(self.state("confirmed"), self.new)
        self.assertEqual(self.state("last-success")["bootId"], self.boot.boot_identity())

    def test_distinct_boots_count_once_then_restore_verified_confirmed_image(self):
        self.assertEqual(self.begin()["attempts"], 1)
        self.assertEqual(self.begin()["attempts"], 1)
        self.next_boot(2)
        self.assertEqual(self.begin()["attempts"], 2)
        self.next_boot(3)
        self.assertTrue(self.begin()["reboot"])
        self.assertEqual(self.state("current"), self.old)
        self.assertEqual(self.state("previous"), self.new)
        self.assertEqual(self.boot.file_hash(self.part), self.old["sha256"])
        self.assertEqual(self.writes, [self.old["sha256"]])
        self.assertTrue(self.state("last-failure")["fallbackAttempted"])
        self.assertFalse((self.boot.STATE / "transaction.json").exists())

    def test_exact_success_clears_trial_and_cancels_reboot(self):
        self.begin()
        self.boot.mark_good(self.policy)
        self.assertEqual(self.state("confirmed"), self.new)
        self.assertFalse((self.boot.STATE / "trial.json").exists())
        self.boot.check_boot(self.policy)
        self.assertNotIn(["systemctl", "reboot"], self.commands)
        self.assertTrue(self.begin()["confirmed"])
        self.assertEqual(self.writes, [])

    def test_running_profile_alone_cannot_acknowledge_a_different_booted_image(self):
        self.begin()
        self.boot.BOOTED.unlink()
        self.boot.BOOTED.symlink_to(self.old["system"])
        with contextlib.redirect_stdout(io.StringIO()):
            self.boot.mark_good(self.policy)
        self.assertEqual(self.state("confirmed"), self.old)
        self.assertTrue((self.boot.STATE / "trial.json").exists())

    def test_phosh_and_kernel_selector_are_required_for_success(self):
        self.begin()
        self.phosh_ready = False
        self.boot.mark_good(self.policy)
        self.assertEqual(self.state("confirmed"), self.old)
        self.phosh_ready = True
        self.boot.CMDLINE.write_text("mobile-nixos.generation=" + self.old["system"])
        self.boot.mark_good(self.policy)
        self.assertEqual(self.state("confirmed"), self.old)

    def test_deadline_requests_only_one_reboot_for_this_kernel_boot(self):
        self.begin()
        self.boot.check_boot(self.policy)
        self.boot.check_boot(self.policy)
        self.assertEqual(self.commands.count(["systemctl", "reboot"]), 1)
        self.assertTrue(self.state("trial")["rebootRequested"])

    def test_stale_deadline_has_no_effect(self):
        self.begin()
        self.next_boot(2)
        self.boot.check_boot(self.policy)
        self.assertNotIn(["systemctl", "reboot"], self.commands)
        self.assertEqual(self.writes, [])

    def test_corrupt_fallback_refuses_before_partition_write(self):
        self.begin()
        self.next_boot(2)
        self.begin()
        self.next_boot(3)
        image = self.boot.record_image(self.old)
        image.chmod(0o600)
        image.write_bytes(b"corrupt")
        with self.assertRaises(self.boot.BootError):
            self.begin()
        self.assertEqual(self.writes, [])
        self.assertEqual(self.state("current"), self.new)

    def test_failed_recovery_is_not_automatically_retried(self):
        self.begin()
        self.next_boot(2)
        self.begin()
        self.next_boot(3)
        with patch.object(
            self.boot, "write_partition", side_effect=OSError("write failure")
        ):
            with self.assertRaises(OSError):
                self.begin()
        self.assertTrue((self.boot.STATE / "transaction.json").exists())
        self.assertTrue(self.state("trial")["fallbackAttempted"])
        with self.assertRaises(self.boot.BootError):
            self.begin()
        self.boot.recover(self.policy)
        self.assertEqual(self.state("current"), self.new)
        with self.assertRaises(self.boot.BootError):
            self.begin()

    def test_multiple_updates_without_reboot_keep_last_confirmed_generation(self):
        self.seed(self.old, self.old, self.old)
        self.boot.install(self.new["system"], self.policy)
        third = self.image(3)
        self.boot.install(third["system"], self.policy)
        self.assertEqual(self.state("current"), third)
        self.assertEqual(self.state("previous"), self.old)
        self.assertEqual(self.state("confirmed"), self.old)
        self.assertEqual(len(list(self.boot.STATE.glob("*.img"))), 2)

    def test_short_write_restores_partition_metadata_and_roots(self):
        third = self.image(3)
        write = self.write_partition

        def short(part, image, expected):
            if expected == third["sha256"]:
                part.write_bytes(b"partial")
                raise OSError("short write")
            write(part, image, expected)

        with patch.object(self.boot, "write_partition", short), self.state_lock():
            with self.assertRaises(OSError):
                self.boot.commit(self.part, third, self.new, self.old)
        self.assertEqual(self.boot.file_hash(self.part), self.new["sha256"])
        self.assertEqual(self.state("current"), self.new)
        self.assertEqual(self.state("previous"), self.old)
        self.assertEqual(
            (self.boot.ROOTS / "mobile-android-current").readlink(),
            Path(self.new["system"]),
        )

    def test_boolean_or_out_of_range_attempt_limits_are_refused(self):
        for limit in [True, -1, 6, "2"]:
            self.policy["maximumBootAttempts"] = limit
            with self.assertRaises(self.boot.BootError):
                self.begin()
        self.assertEqual(self.writes, [])

    def test_boolean_attempt_count_is_refused(self):
        self.begin()
        trial = self.state("trial")
        trial["attempts"] = True
        self.boot.json_write(self.boot.STATE / "trial.json", trial)
        with self.assertRaises(self.boot.BootError):
            self.begin()
        self.assertEqual(self.writes, [])

    def command_spec(self, length):
        selector = "mobile-nixos.generation=" + self.new["system"]
        system, spec, metadata, initrd = self.systems[self.new["system"]]
        spec = {**spec, "kernelParams": ["x=" + "a" * (length - len(selector) - 3)]}
        self.assertEqual(len((spec["kernelParams"][0] + " " + selector).encode()), length)
        return system, spec, metadata, initrd

    def test_511_byte_command_keeps_selector_and_nul_in_primary_header_field(self):
        system, spec, metadata, initrd = self.command_spec(511)
        output = self.root / "boundary.img"
        self.boot.render(system, spec, metadata, initrd, output)
        header = output.read_bytes()[:self.boot.PAGE]
        command = header[64:576].split(b"\0", 1)[0]
        self.assertEqual(len(command), 511)
        self.assertEqual(header[575], 0)
        self.assertEqual(command.decode().split()[-1], "mobile-nixos.generation=" + system)
        self.assertEqual(header[608:1632], bytes(1024))

    def test_oversized_command_is_rejected_before_creating_an_image(self):
        for length in (512, 641, 1023):
            with self.subTest(length=length):
                system, spec, metadata, initrd = self.command_spec(length)
                output = self.root / f"oversized-{length}.img"
                with self.assertRaisesRegex(self.boot.BootError, "511-byte"):
                    self.boot.render(system, spec, metadata, initrd, output)
                self.assertFalse(output.exists())

    def test_oversized_install_preserves_partition_and_retained_state(self):
        self.systems[self.new["system"]] = self.command_spec(641)
        before = {name: self.state(name) for name in ("current", "previous", "confirmed")}
        digest = self.boot.file_hash(self.part)
        with self.assertRaisesRegex(self.boot.BootError, "511-byte"):
            self.boot.install(self.new["system"], self.policy)
        self.assertEqual(self.writes, [])
        self.assertEqual(self.boot.file_hash(self.part), digest)
        self.assertEqual({name: self.state(name) for name in before}, before)
        self.assertFalse((self.boot.STATE / "transaction.json").exists())

    def test_oversized_retained_image_cannot_be_selected(self):
        system, spec, _, _ = self.command_spec(641)
        command = (spec["kernelParams"][0] + " mobile-nixos.generation=" + system).encode()
        # Reproduce an image admitted by the old renderer, including extra_cmdline.
        raw = bytearray(self.boot.record_image(self.new).read_bytes())
        raw[64:576] = command[:512]
        raw[608:1632] = command[512:].ljust(1024, b"\0")
        temporary = self.root / "legacy-oversized.img"
        temporary.write_bytes(raw)
        retained = {**self.new, "sha256": self.boot.keep_image(temporary)}
        self.seed(self.old, retained, self.old)
        with self.assertRaisesRegex(self.boot.BootError, "511-byte"):
            self.boot.select(system, self.policy)
        self.assertEqual(self.writes, [])
        self.assertEqual(self.boot.file_hash(self.part), self.old["sha256"])
        self.assertEqual(self.state("current"), self.old)
        self.assertEqual(self.state("previous"), retained)
        self.assertFalse((self.boot.STATE / "selection-reboot.json").exists())


if __name__ == "__main__":
    unittest.main()

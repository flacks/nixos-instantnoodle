"""Verify boot preparation ordering and refusal to republish uncertain DMA."""

import hashlib
import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import prepare


class PrepareTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.addCleanup(self.temporary.cleanup)
        self.root = Path(self.temporary.name)
        self.qualification = self.root / "run/qualified.json"
        self.config = {
            "boot": "",
            "kernel": str(self.root / "kernel"),
            "modules": {},
            "module_files": {},
        }
        self.write("proc/sys/kernel/random/boot_id", "boot one")
        self.write("proc/device-tree/compatible", "oneplus,instantnoodle\0")
        self.write("kernel/Image", "kernel")
        self.write("run/booted-system/placeholder", "")
        (self.root / "run/booted-system/kernel").symlink_to(self.root / "kernel/Image")
        for name in prepare.runtime.REQUIRED_MODULES:
            self.config["modules"][name] = hashlib.sha256(name.encode()).hexdigest()
            self.config["module_files"][name] = "/modules/" + name + ".ko"
            if name not in prepare.HELPERS:
                self.load(name)
        self.calls = []
        self.fail_at = None
        self.pid = "123"
        self.invocation = "a" * 32
        self.restart_after = None

    def write(self, name, value):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(value)

    def load(self, name):
        self.write(f"sys/module/{name}/notes/.note.gnu.build-id", name)
        if name == "oneplus8_voice_mailbox":
            for key, value in (("result", "0"), ("invalidated", "N")):
                self.write(f"sys/module/{name}/parameters/{key}", value)

    def command(self, args):
        if args[0] == "systemctl":
            return f"MainPID={self.pid}\nInvocationID={self.invocation}"
        self.assertEqual(args[0], "insmod")
        name = Path(args[1]).stem
        self.calls.append(name)
        if name == self.fail_at:
            raise RuntimeError("Injected registration failure")
        self.assertTrue((self.root / "run/oneplus8-voice-boot.json").exists())
        self.assertEqual(
            args[2:],
            ["arm=1"] + (["hold_seconds=1"] if name.endswith("mailbox") else []),
        )
        self.load(name)
        if name == self.restart_after:
            self.invocation = "b" * 32
        return ""

    def run_prepare(self):
        # File ownership is enforced by runtime.read_configuration in the real
        # root service. The unprivileged fixture substitutes only that boundary.
        with patch.object(
            prepare.runtime, "read_configuration", lambda p: json.loads(p.read_text())
        ):
            prepare.prepare(self.config, self.qualification, self.root, self.command)

    def test_success_and_service_restart_do_not_repeat_registrations(self):
        self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))
        self.assertEqual(json.loads(self.qualification.read_text())["boot"], "boot one")
        self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_failure_does_not_publish_qualification_or_retry_firmware(self):
        self.fail_at = prepare.HELPERS[1]
        with self.assertRaises(RuntimeError):
            self.run_prepare()
        self.assertFalse(self.qualification.exists())
        self.fail_at = None
        with self.assertRaisesRegex(RuntimeError, "already attempted"):
            self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS[:2]))

    def test_changed_kernel_or_loaded_core_never_touches_firmware(self):
        self.config["kernel"] += "-other"
        with self.assertRaisesRegex(RuntimeError, "matching voice kernel"):
            self.run_prepare()
        self.assertEqual(self.calls, [])
        self.config["kernel"] = str(self.root / "kernel")
        self.load("q6voice")
        self.write("sys/module/q6voice/notes/.note.gnu.build-id", "different")
        with self.assertRaisesRegex(
            RuntimeError, "modules are missing or have changed"
        ):
            self.run_prepare()
        self.assertEqual(self.calls, [])

    def test_audio_process_restart_refuses_reuse(self):
        self.run_prepare()
        self.pid = "124"
        with self.assertRaisesRegex(RuntimeError, "already attempted"):
            self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_restart_after_preparation_refuses_runtime_even_with_reused_pid(self):
        self.run_prepare()
        config = json.loads(self.qualification.read_text())
        prepare.runtime.require_audio_owner(config, self.command)
        self.invocation = "b" * 32
        with self.assertRaisesRegex(RuntimeError, "AudioPD restarted"):
            prepare.runtime.require_audio_owner(config, self.command)
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_restart_during_registration_never_publishes_qualification(self):
        for helper in prepare.HELPERS:
            with self.subTest(helper=helper):
                self.setUp()
                self.restart_after = helper
                with self.assertRaisesRegex(RuntimeError, "AudioPD restarted"):
                    self.run_prepare()
                self.assertFalse(self.qualification.exists())
                calls = list(self.calls)
                with self.assertRaisesRegex(RuntimeError, "already attempted"):
                    self.run_prepare()
                self.assertEqual(self.calls, calls)

    def test_processor_reset_refuses_reuse(self):
        self.run_prepare()
        self.write("sys/module/oneplus8_voice_mailbox/parameters/invalidated", "Y")
        with self.assertRaisesRegex(RuntimeError, "reboot recovery"):
            self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_existing_unowned_helper_is_never_replaced(self):
        self.load(prepare.HELPERS[0])
        with self.assertRaisesRegex(RuntimeError, "another owner"):
            self.run_prepare()
        self.assertEqual(self.calls, [])

    def test_readiness_requires_mhi_child_and_complete_voice_pcm(self):
        self.assertFalse(prepare.kernel_ready(self.config, self.root))
        (self.root / "sys/bus/mhi/devices/mhi1_AUDIO_VOICE_0").mkdir(parents=True)
        self.assertFalse(prepare.kernel_ready(self.config, self.root))
        self.write("proc/asound/pcm", "00-06: VoiceMMode1  : playback 1 : capture 1\n")
        self.assertTrue(prepare.kernel_ready(self.config, self.root))
        self.write("proc/asound/pcm", "00-06: VoiceMMode1  : playback 1\n")
        self.assertFalse(prepare.kernel_ready(self.config, self.root))


unittest.main()

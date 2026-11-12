"""Verify boot preparation ordering and refusal to republish uncertain DMA."""

import hashlib
import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).parents[1] / "embedded-sdx55-boot"))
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



class GenerationPrepareTests(unittest.TestCase):
    write = PrepareTests.write
    run_prepare = PrepareTests.run_prepare

    def setUp(self):
        PrepareTests.setUp(self)
        self.config["operational_modem"] = True
        self.insertions = []
        self.generation = 1
        self.sequence = 1
        self.set_generation(1, publication=False)

    def set_generation(self, number, publication=True):
        self.generation = number
        self.sequence = number
        status = json.loads((Path(__file__).parent / "testdata/kernel-status-v1.json").read_text())["cases"]["ready"]
        status.update(generation=number, context_generation=number,
                      power_up_generation=number, start_generation=number,
                      start_attempted=True, start_result=0)
        if number > 1:
            status.update(source_generation=number-1, retired_generation=number-1,
                          joined_generation=number-1, dma_fenced=True,
                          old_retired=True, retirement_verified=True)
        self.write("sys/bus/pci/devices/0002:01:00.0/operational_recovery_status", json.dumps(status))
        if publication:
            self.publication()

    def publication(self, **changes):
        value = dict(version=1, generation_bound=True,
                     attempt_generation=self.generation, generation=self.generation,
                     sequence=self.sequence, result=0, submitted=True,
                     invalidated=False, permanent_fault=False)
        value.update(changes)
        self.write("sys/module/oneplus8_voice_mailbox/parameters/publication", json.dumps(value))

    def load(self, name):
        PrepareTests.load(self, name)
        if name == "oneplus8_voice_mailbox":
            self.publication()

    def command(self, args):
        if args[0] == "insmod":
            self.insertions.append(list(args))
        return PrepareTests.command(self, [x for x in args if x != "recover=1"])

    def stopped_runtime(self, **changes):
        old = json.loads(self.qualification.read_text())
        state = dict(boot="boot one", phase="stopped", modem=old.get("modem"),
                     children_joined=True, calibration_balanced=True, finished=1.0)
        state.update(changes)
        self.write("run/oneplus8-voice-runtime/lock", "")
        self.write("run/oneplus8-voice-runtime/state.json", json.dumps(state))

    def test_new_generation_requires_proven_old_runtime_teardown(self):
        self.run_prepare()
        self.set_generation(2)
        with self.assertRaisesRegex(RuntimeError, "runtime teardown"):
            self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_current_generation_reuses_exact_atomic_publication(self):
        self.run_prepare()
        qualified = json.loads(self.qualification.read_text())
        self.assertEqual(qualified["modem"], dict(version=1, generation=1, mailbox_sequence=1))
        self.assertEqual(self.insertions[-1][2:], ["arm=1", "hold_seconds=1", "recover=1"])
        self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_new_generation_reuses_pinned_helpers_after_teardown(self):
        self.run_prepare()
        self.stopped_runtime()
        self.set_generation(2)
        self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))
        qualified = json.loads(self.qualification.read_text())
        self.assertEqual(qualified["modem"], dict(version=1, generation=2, mailbox_sequence=2))
        journal = json.loads((self.root / "run/oneplus8-voice-boot.json").read_text())
        self.assertEqual(journal["version"], 2)
        self.assertEqual(journal["phase"], "ready")

    def test_unjoined_unbalanced_or_stale_runtime_cannot_refresh(self):
        self.run_prepare()
        for change in (dict(children_joined=False), dict(calibration_balanced=False),
                       dict(modem=dict(version=1, generation=9, mailbox_sequence=9)),
                       dict(boot="different"), dict(finished=None)):
            self.stopped_runtime(**change)
            self.set_generation(2)
            with self.subTest(change=change), self.assertRaisesRegex(RuntimeError, "runtime teardown"):
                self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_live_runtime_lock_prevents_refresh(self):
        import fcntl
        self.run_prepare()
        self.stopped_runtime()
        self.set_generation(2)
        with (self.root / "run/oneplus8-voice-runtime/lock").open("a") as owner:
            fcntl.flock(owner, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with self.assertRaisesRegex(RuntimeError, "runtime teardown"):
                self.run_prepare()

    def test_malformed_teardown_identity_cannot_match_by_numeric_coercion(self):
        self.run_prepare()
        self.stopped_runtime(modem=dict(version=True, generation=True, mailbox_sequence=True))
        self.set_generation(2)
        with self.assertRaises(RuntimeError):
            self.run_prepare()

    def test_journal_version_has_an_exact_integer_type(self):
        self.run_prepare()
        path = self.root / "run/oneplus8-voice-boot.json"
        state = json.loads(path.read_text())
        state["version"] = 2.0
        path.write_text(json.dumps(state))
        with self.assertRaisesRegex(RuntimeError, "already attempted"):
            self.run_prepare()

    def test_retained_calibration_prevents_refresh(self):
        self.run_prepare()
        self.stopped_runtime()
        self.set_generation(2)
        (self.root / "sys/module/oneplus8_voice_calibration/parameters").mkdir(parents=True)
        with self.assertRaisesRegex(RuntimeError, "runtime teardown"):
            self.run_prepare()

    def test_kernel_retirement_must_cover_previous_generation(self):
        self.run_prepare()
        self.stopped_runtime()
        self.set_generation(2)
        path = self.root / "sys/bus/pci/devices/0002:01:00.0/operational_recovery_status"
        status = json.loads(path.read_text())
        status["retirement_verified"] = False
        path.write_text(json.dumps(status))
        with self.assertRaisesRegex(RuntimeError, "retirement"):
            self.run_prepare()

    def test_stale_or_unacknowledged_publication_never_requalifies(self):
        self.run_prepare()
        self.stopped_runtime()
        self.set_generation(2)
        for changes in (dict(generation=1), dict(sequence=1), dict(result=-110),
                        dict(invalidated=True), dict(permanent_fault=True),
                        dict(generation_bound=False)):
            self.publication(**changes)
            with self.subTest(changes=changes), self.assertRaises(RuntimeError):
                self.run_prepare()
        self.assertEqual(self.calls, list(prepare.HELPERS))

    def test_preparing_journal_is_preserved_after_failure(self):
        self.fail_at = prepare.HELPERS[1]
        with self.assertRaises(RuntimeError):
            self.run_prepare()
        original = (self.root / "run/oneplus8-voice-boot.json").read_bytes()
        self.fail_at = None
        self.set_generation(2)
        with self.assertRaisesRegex(RuntimeError, "already attempted"):
            self.run_prepare()
        self.assertEqual((self.root / "run/oneplus8-voice-boot.json").read_bytes(), original)

    def test_generation_change_during_registration_never_qualifies(self):
        original = self.command
        def changed(args):
            value = original(args)
            if args[0] == "insmod" and Path(args[1]).stem == prepare.HELPERS[-1]:
                self.set_generation(2)
            return value
        self.command = changed
        with self.assertRaisesRegex(RuntimeError, "generation"):
            self.run_prepare()
        self.assertFalse(self.qualification.exists())

    def test_audio_change_during_qualification_does_not_publish_ready(self):
        replace = prepare._replace_json
        def changed(path, value):
            replace(path, value)
            if path == self.qualification:
                self.invocation = "b" * 32
        with patch.object(prepare, "_replace_json", changed):
            with self.assertRaisesRegex(RuntimeError, "AudioPD restarted"):
                self.run_prepare()
        state = json.loads((self.root / "run/oneplus8-voice-boot.json").read_text())
        self.assertEqual(state["phase"], "preparing")

    def test_publication_change_during_qualification_does_not_publish_ready(self):
        replace = prepare._replace_json
        def changed(path, value):
            replace(path, value)
            if path == self.qualification:
                self.sequence += 1
                self.publication()
        with patch.object(prepare, "_replace_json", changed):
            with self.assertRaisesRegex(RuntimeError, "publication changed"):
                self.run_prepare()
        state = json.loads((self.root / "run/oneplus8-voice-boot.json").read_text())
        self.assertEqual(state["phase"], "preparing")


unittest.main()

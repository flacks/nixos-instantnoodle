"""A masked static runtime must not hide the current generation's owner."""

import copy
import json
from pathlib import Path
import tempfile
import unittest
from types import SimpleNamespace
from unittest.mock import patch

from hardware import Hardware


UNIT = "oneplus8-voice-runtime@g7-" + "a" * 32 + ".service"


class RuntimeOwnerTests(unittest.TestCase):
    def setUp(self):
        self.h = Hardware.__new__(Hardware)
        self.h.config = {
            "boot": "current-boot", "kernel": "kernel", "operational_modem": True,
            "modem": {"version": 1, "generation": 7, "mailbox_sequence": 3},
        }
        self.h.manifest = {
            "kernel": "kernel", "core": {"q6core": "note"}, "note_sha256": "note",
            "topology": {"note_sha256": "note"},
        }
        self.h.runtime = SimpleNamespace(
            validate_boot=lambda config: None,
            require_audio_owner=lambda config: "audio-owner",
            digest=lambda path: "note",
            mixer=lambda *args: "off",
        )
        self.h.bridge = SimpleNamespace(command=self.command, active=lambda call: True)
        self.h.child = None
        self.state = {
            "phase": "ready", "boot": "current-boot", "audio_pd": "audio-owner",
            "modem": copy.deepcopy(self.h.config["modem"]),
        }
        self.unit = UNIT
        self.invocation = "b" * 32
        self.static_active = False
        self.commands = []

    def command(self, argv):
        self.commands.append(argv)
        if argv[:2] == ["systemctl", "show"]:
            if argv[2] == self.unit or self.static_active:
                return "MainPID=42\nInvocationID=" + self.invocation + "\nActiveState=active\n"
            return "MainPID=0\nInvocationID=\nActiveState=inactive\n"
        self.assertEqual(argv[-2:], ["s", "org.freedesktop.ModemManager1"])
        return 's ":1.42"\n'

    def validate(self, environment=None):
        if environment is None:
            environment = {"ONEPLUS8_VOICE_RUNTIME_UNIT": UNIT}
        with (
            patch.dict("hardware.os.environ", environment, clear=True),
            patch("hardware.Path.read_text", return_value="Y\n"),
            patch("hardware.read_root_json", return_value=self.state),
        ):
            return self.h.validate()

    def test_current_instance_is_usable_when_static_service_is_masked(self):
        identity = self.validate()
        self.assertEqual(identity["modem"], 's ":1.42"')
        self.assertEqual(self.commands[0][2], UNIT)

    def test_missing_instance_does_not_fall_back_to_static_service(self):
        self.static_active = True
        with self.assertRaises(RuntimeError):
            self.validate({})
        self.assertEqual(self.commands, [])

    def test_foreign_or_malformed_instance_is_rejected_before_query(self):
        self.static_active = True
        for unit in (
            UNIT.replace("@g7-", "@g6-"), UNIT.replace("@g7-", "@g07-"),
            "oneplus8-voice-runtime.service", UNIT.replace("a" * 32, "a" * 31),
            "../" + UNIT, UNIT + "\n",
        ):
            with self.subTest(unit=unit), self.assertRaises(RuntimeError):
                self.validate({"ONEPLUS8_VOICE_RUNTIME_UNIT": unit})
            self.assertEqual(self.commands, [])

    def test_ready_record_must_match_the_qualified_modem_publication(self):
        self.static_active = True
        for field in ("generation", "mailbox_sequence"):
            with self.subTest(field=field):
                self.state["modem"] = dict(self.h.config["modem"])
                self.state["modem"][field] -= 1
                with self.assertRaises(RuntimeError):
                    self.validate()
                self.assertEqual(self.commands, [])

    def test_legacy_mode_uses_the_normal_static_service(self):
        del self.h.config["operational_modem"], self.h.config["modem"]
        del self.state["modem"]
        self.unit = "oneplus8-voice-runtime"
        self.validate({})
        self.assertEqual(self.commands[0][2], "oneplus8-voice-runtime")

    def test_replaced_runtime_invocation_invalidates_a_bound_call(self):
        self.h.bound = self.validate()
        self.h.call = "/org/freedesktop/ModemManager1/Call/1"
        self.invocation = "c" * 32
        with (
            patch.dict("hardware.os.environ", {"ONEPLUS8_VOICE_RUNTIME_UNIT": UNIT}),
            patch("hardware.Path.read_text", return_value="Y\n"),
            patch("hardware.read_root_json", return_value=self.state),
            self.assertRaises(RuntimeError),
        ):
            self.h.check()

    def test_dirty_record_carries_the_qualified_modem_publication(self):
        with tempfile.TemporaryDirectory() as directory:
            args = SimpleNamespace(
                qualification="qualification", manifest="manifest",
                state=str(Path(directory) / "state.json"),
            )
            self.h.runtime.read_configuration = lambda path: self.h.config
            def read(path):
                return self.h.manifest if str(path) == "manifest" else self.state
            with (
                patch.dict("hardware.os.environ", {"ONEPLUS8_VOICE_RUNTIME_UNIT": UNIT}),
                patch("hardware.Path.read_text", return_value="Y\n"),
                patch("hardware.read_root_json", side_effect=read),
            ):
                owner = Hardware(self.h.runtime, self.h.bridge, args)
                owner.dirty()
            saved = json.loads(Path(args.state).read_text())
            self.assertEqual(saved["modem"], {"version": 1, "generation": 7, "mailbox_sequence": 3})
            self.assertTrue(saved["dirty"])
            self.assertFalse(saved["clean"])


if __name__ == "__main__":
    unittest.main()

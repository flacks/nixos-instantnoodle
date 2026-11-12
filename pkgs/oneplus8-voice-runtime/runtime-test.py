#!/usr/bin/env python3
"""Verify session ownership and failure cleanup without phone hardware."""

import importlib.util
import itertools
import json
import re
import subprocess
import sys
import tempfile
import types
import unittest
from contextlib import ExitStack
from pathlib import Path
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    "runtime", Path(__file__).with_name("runtime.py")
)
runtime = importlib.util.module_from_spec(spec)
spec.loader.exec_module(runtime)


class Child:
    def __init__(self, name, events, stopped=False):
        self.name, self.events, self.stopped = name, events, stopped

    def poll(self):
        return 0 if self.stopped else None

    def terminate(self):
        self.events.append(self.name)
        self.stopped = True

    def wait(self, timeout):
        assert self.stopped


class RuntimeTests(unittest.TestCase):
    def test_teardown_receipt_follows_child_join_and_calibration_release(self):
        events = []
        children = [Child(name, events) for name in ("pdr", "apr", "pcm")]
        state = dict(boot="boot", phase="stopped", modem=dict(version=1, generation=1, mailbox_sequence=1))
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            params = root / "calibration/parameters"
            params.mkdir(parents=True)
            for key, value in dict(prepared=2, released=2, retained="N", invalidated="N").items():
                (params / key).write_text(str(value))
            balanced = runtime.balanced
            def release(argv):
                self.assertEqual(argv, ["rmmod", "oneplus8_voice_calibration"])
                events.append("release")
                for path in params.iterdir():
                    path.unlink()
                params.rmdir()
                params.parent.rmdir()
            with patch.object(runtime, "RUN", root), patch.object(runtime, "CALIBRATION", params), \
                 patch.object(runtime, "balanced", lambda: balanced(params)), \
                 patch.object(runtime, "command", release):
                runtime.finish_runtime(state, children, True, {}, 0)
            receipt = json.loads((root / "state.json").read_text())
            self.assertEqual(events, ["pcm", "apr", "pdr", "release"])
            self.assertTrue(receipt["children_joined"])
            self.assertTrue(receipt["calibration_balanced"])
            self.assertEqual(receipt["modem"], state["modem"])
            self.assertGreater(receipt["finished"], 0)

    def test_unjoined_helper_cannot_publish_teardown_receipt(self):
        class Stuck(Child):
            def wait(self, timeout):
                raise subprocess.TimeoutExpired("pcm", timeout)
            def kill(self):
                pass
        state = dict(phase="stopped")
        with tempfile.TemporaryDirectory() as directory, patch.object(runtime, "RUN", Path(directory)):
            with self.assertRaises(subprocess.TimeoutExpired):
                runtime.finish_runtime(state, [Stuck("pcm", [])], False, {}, 0)
            self.assertNotIn("children_joined", state)
            self.assertFalse((Path(directory) / "state.json").exists())

    def test_unbalanced_calibration_remains_loaded_and_unqualified(self):
        state = dict(phase="stopped")
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            params = root / "calibration/parameters"
            params.mkdir(parents=True)
            with patch.object(runtime, "RUN", root), patch.object(runtime, "CALIBRATION", params), \
                 patch.object(runtime, "balanced", return_value=False), \
                 patch.object(runtime, "command", side_effect=AssertionError("must retain calibration")):
                runtime.finish_runtime(state, [], True, {}, 0)
            self.assertEqual(state["phase"], "failed")
            self.assertFalse(state["calibration_balanced"])
            self.assertTrue(params.exists())

    def run_modem_startup(self, responses, expected_error=None, message=""):
        """Run the real startup path up to its first AudioPD inspection."""

        class ReadyForAudio(Exception):
            pass

        now = [0.0]
        queries = []
        results = iter(responses)
        read_text = Path.read_text
        path_open = Path.open

        def query(argv, **kwargs):
            self.assertEqual(
                argv[-2:], ["org.freedesktop.ModemManager1.Modem.Voice", "Calls"]
            )
            queries.append((now[0], kwargs.get("timeout", 10)))
            result = next(results)
            if isinstance(result, subprocess.TimeoutExpired):
                now[0] += kwargs["timeout"]
            if isinstance(result, Exception):
                raise result
            return result

        def sleep(seconds):
            now[0] += seconds

        def read(path, *args, **kwargs):
            if str(path) == "/proc/asound/pcm":
                return "00-01: VoiceMMode1 : playback 1 : capture 1\n"
            return read_text(path, *args, **kwargs)

        with tempfile.TemporaryDirectory() as directory, ExitStack() as stack:

            def open_path(path, *args, **kwargs):
                handle = path_open(path, *args, **kwargs)
                if path.name == "lock":
                    stack.enter_context(handle)
                return handle

            root = Path(directory)
            library = root / "share/oneplus8-voice-transport-diagnostic"
            library.mkdir(parents=True)
            (library / "oneplus8-voice-pdr-probe.py").write_text("")
            for owner, name, value in (
                (runtime, "RUN", root / "run"),
                (runtime, "TRANSPORT", root),
                (runtime, "CALIBRATION", root / "absent"),
                (runtime, "HOST_PCM", False),
                (runtime, "command", query),
                (runtime.os, "geteuid", lambda: 0),
                (runtime.os, "umask", lambda _: None),
                (runtime, "read_configuration", lambda _: {}),
                (runtime, "validate_boot", lambda _: None),
                (runtime.time, "monotonic", lambda: now[0]),
                (runtime.time, "sleep", sleep),
                (sys, "argv", ["runtime", "--qualification", "unused"]),
                (sys, "path", list(sys.path)),
                (Path, "read_text", read),
                (Path, "open", open_path),
            ):
                stack.enter_context(patch.object(owner, name, value))
            stack.enter_context(
                patch.dict(
                    sys.modules,
                    {"lifetime": types.SimpleNamespace(check_mailbox=lambda: None)},
                )
            )
            stack.enter_context(
                patch.object(runtime, "require_audio_owner", side_effect=ReadyForAudio)
            )
            with self.assertRaisesRegex(expected_error or ReadyForAudio, message):
                runtime.main()
        return queries, now[0]

    def test_runtime_waits_for_modem_interface_after_service_restart(self):
        absent = subprocess.CalledProcessError(1, "busctl")
        self.assertEqual(len(self.run_modem_startup([absent, absent, "v ao 0"])[0]), 3)

    def test_runtime_starts_immediately_when_modem_is_ready(self):
        queries, elapsed = self.run_modem_startup(["v ao 0"])
        self.assertEqual(len(queries), 1)
        self.assertEqual(elapsed, 0)

    def test_runtime_does_not_treat_an_active_call_or_invalid_reply_as_idle(self):
        for reply in ("v ao 1 /call/1", "", "ao 0", "v ao 0 extra"):
            with self.subTest(reply=reply):
                queries, elapsed = self.run_modem_startup(
                    [reply], RuntimeError, "Finish the current call"
                )
                self.assertEqual(len(queries), 1)
                self.assertEqual(elapsed, 0)

    def test_runtime_bounds_missing_or_unresponsive_modem_wait(self):
        for failure in (
            subprocess.CalledProcessError(1, "busctl"),
            subprocess.TimeoutExpired("busctl", 2),
        ):
            with self.subTest(failure=type(failure).__name__):
                queries, elapsed = self.run_modem_startup(
                    itertools.repeat(failure),
                    RuntimeError,
                    "Modem call interface did not become ready",
                )
                self.assertGreater(len(queries), 1)
                self.assertEqual(elapsed, 30)
                self.assertTrue(all(0 < budget <= 2 for _, budget in queries))

    def test_runtime_fails_without_retry_when_busctl_is_missing(self):
        queries, elapsed = self.run_modem_startup(
            [FileNotFoundError("busctl")], FileNotFoundError, "busctl"
        )
        self.assertEqual(len(queries), 1)
        self.assertEqual(elapsed, 0)

    def test_runtime_rejects_restarted_audio_owner_even_with_reused_pid(self):
        config = {"audio_pd": {"pid": "123", "invocation": "a" * 32}}
        same = lambda _argv: "MainPID=123\nInvocationID=" + "a" * 32
        self.assertEqual(runtime.require_audio_owner(config, same), config["audio_pd"])
        for pid, invocation in (("124", "b" * 32), ("123", "b" * 32), ("0", "")):
            with self.assertRaises(RuntimeError):
                runtime.require_audio_owner(
                    config, lambda _argv: f"MainPID={pid}\nInvocationID={invocation}"
                )
        with self.assertRaises(RuntimeError):
            runtime.require_audio_owner({}, same)

    def test_desktop_profile_changes_do_not_reconfigure_live_voice_ports(self):
        # Calls can switch UCM before q6voiced sees hangup, or after it opens
        # an incoming call. The real kernel rejects selector writes in both
        # cases, even when the requested value matches the existing one.
        selectors = {
            "VoiceMMode1 Capture Mixer TX_CODEC_DMA_TX_3",
            "TERT_MI2S_RX Voice Mixer VoiceMMode1",
        }
        for name in selectors:
            self.assertEqual(runtime.IDLE_CONTROLS[name], "on")
        ucm = Path(__file__).parents[2] / "system/mobile/oneplus8/audio/VoiceCall.conf"
        if not ucm.exists():
            # Nix passes the paired UCM file beside the installed test source.
            ucm = Path(__file__).with_name("VoiceCall.conf")
        commands = re.findall(r'cset "name=\'([^\']+)\' ([^\"]+)"', ucm.read_text())
        self.assertTrue(commands)
        for name, _value in commands:
            self.assertNotIn(name, selectors, "UCM would race the voice PCM owner")

    def test_pcm_closes_before_transport_withdrawal(self):
        events = []
        children = [Child(name, events) for name in ("pdr", "apr", "pcm")]
        runtime.stop_children(children)
        self.assertEqual(events, ["pcm", "apr", "pdr"])
        runtime.stop_children(children)
        self.assertEqual(len(events), 3)

    def test_failed_transport_still_closes_pcm_first(self):
        events = []
        children = [
            Child(name, events, stopped=name == "apr") for name in ("pdr", "apr", "pcm")
        ]
        runtime.stop_children(children)
        self.assertEqual(events, ["pcm", "pdr"])

    def test_only_acknowledged_balanced_calibration_can_unload(self):
        with tempfile.TemporaryDirectory() as directory:
            params = Path(directory)
            for prepared, released, retained, invalidated, expected in (
                (0, 0, "N", "N", True),
                (100, 100, "N", "N", True),
                (1, 0, "Y", "N", False),
                (1, 1, "N", "Y", False),
                (0, 0, "Y", "N", False),
                (1, 0, "N", "N", False),
            ):
                for name, value in dict(
                    prepared=prepared,
                    released=released,
                    retained=retained,
                    invalidated=invalidated,
                ).items():
                    (params / name).write_text(str(value))
                self.assertEqual(runtime.balanced(params), expected)


unittest.main()

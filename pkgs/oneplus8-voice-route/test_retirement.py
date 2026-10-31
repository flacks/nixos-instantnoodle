"""A replacement listener requires explicit retired-owner qualification."""

from pathlib import Path
from types import SimpleNamespace
import fcntl
import tempfile
import unittest
from unittest.mock import patch

from hardware import Hardware
import main


class ListenerReached(Exception):
    pass


class StartupTests(unittest.TestCase):
    def startup(self, previous, retired):
        events = []

        class QualifiedHardware:
            def __init__(self, *args):
                events.append("qualified-current-runtime")

            def require_retired(hardware, record):
                with (Path(directory) / "lock").open() as contender:
                    with self.assertRaises(BlockingIOError):
                        fcntl.flock(contender, fcntl.LOCK_EX | fcntl.LOCK_NB)
                events.append("exclusive-lock-held")
                events.append(("retired-check", record))
                if not retired:
                    raise RuntimeError("Retirement not proven")

        def listener(*args):
            events.append("listener")
            raise ListenerReached

        with tempfile.TemporaryDirectory() as directory:
            state = Path(directory) / "state.json"
            state.write_text('{"historical-evidence":"untouched"}\n')
            original = state.read_bytes()
            argv = ["route", "--qualification", "q", "--manifest", "m",
                    "--uid", "1000", "--directory", directory]
            with (
                patch.object(main.sys, "argv", argv),
                patch.object(main.os, "geteuid", return_value=0),
                patch.object(main.os, "umask", return_value=0o077),
                patch.object(main.signal, "signal"),
                patch.object(main, "module", return_value=SimpleNamespace()),
                patch.object(main, "read_root_json", return_value=previous),
                patch.object(main, "Hardware", QualifiedHardware),
                patch.object(main.socket, "socket", listener),
            ):
                try:
                    main.main()
                except (ListenerReached, RuntimeError) as error:
                    result = error
            # Retain the exception/traceback deliberately: lifetime must end
            # explicitly on failure, without waiting for GC or process exit.
            with (Path(directory) / "lock").open() as contender:
                fcntl.flock(contender, fcntl.LOCK_EX | fcntl.LOCK_NB)
            self.assertEqual(state.read_bytes(), original)
        return events, result

    def test_dirty_retired_record_is_checked_before_opening_listener(self):
        record = {"clean": False, "dirty": True, "modem": {"generation": 1}}
        events, result = self.startup(record, retired=True)
        self.assertIsInstance(result, ListenerReached)
        self.assertEqual(events, ["qualified-current-runtime", "exclusive-lock-held",
                                  ("retired-check", record), "listener"])
        self.assertEqual(record, {"clean": False, "dirty": True, "modem": {"generation": 1}})

    def test_unproved_retirement_does_not_open_listener(self):
        record = {"clean": False, "dirty": True}
        events, result = self.startup(record, retired=False)
        self.assertIsInstance(result, RuntimeError)
        self.assertEqual(str(result), "Retirement not proven")
        self.assertNotIn("listener", events)

    def test_clean_predecessor_does_not_need_retirement_admission(self):
        events, result = self.startup({"clean": True}, retired=False)
        self.assertIsInstance(result, ListenerReached)
        self.assertEqual(events, ["listener"])

    def test_nonboolean_clean_marker_requires_retirement_qualification(self):
        for marker in (1, "true", None):
            with self.subTest(marker=marker):
                events, result = self.startup({"clean": marker, "dirty": True}, retired=False)
                self.assertIsInstance(result, RuntimeError)
                self.assertEqual(str(result), "Retirement not proven")
                self.assertNotIn("listener", events)


class HardwareRetirementTests(unittest.TestCase):
    def test_open_pcm_blocks_retired_record_admission(self):
        hardware = Hardware.__new__(Hardware)
        hardware.config = {"boot": "current"}
        hardware.runtime = SimpleNamespace(generation=SimpleNamespace(
            require_retired_route=lambda previous, current: None,
        ))
        hardware.pcm_closed = lambda: False
        hardware.validate = lambda: self.fail("Open PCM cannot reach current-owner validation")
        with self.assertRaisesRegex(RuntimeError, "PCM"):
            hardware.require_retired({"dirty": True})


if __name__ == "__main__":
    unittest.main()

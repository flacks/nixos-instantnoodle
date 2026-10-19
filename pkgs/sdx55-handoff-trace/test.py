import importlib.util
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    "handoff", Path(__file__).with_name("trace.py")
)
trace = importlib.util.module_from_spec(spec)
spec.loader.exec_module(trace)

GPIO = """gpiochip0: parent: platform/f100000.pinctrl, f100000.pinctrl:
 gpio1   : in  low  func0 2mA pull down
 gpio3   : in  high func0 2mA pull down
 gpio56  : out high func0 2mA pull down
 gpio57  : out low  func0 2mA pull down
gpiochip1: unrelated:
 gpio3   : in  low func0
"""


class TraceTest(unittest.TestCase):
    def test_gpio_owner_and_polarity(self):
        self.assertEqual(
            trace.board_signals(GPIO),
            {
                "modem_error": False,
                "modem_status": True,
                "host_status": True,
                "host_error": False,
            },
        )
        with self.assertRaises(ValueError):
            trace.board_signals(GPIO.replace(" gpio57", " gpio58"))

    def test_execution_environment_and_invalid_mmio(self):
        line = "worker-91 [001] .... 40.100: mhi_intvec_states: mhi1: Local EE: SECONDARY BOOTLOADER State: M0 Device EE: MISSION MODE Dev State: M0"
        self.assertEqual(trace.parse_event(line, "mhi1")["device_ee"], "MISSION MODE")
        line = line.replace("Device EE: MISSION MODE", "Device EE: 0xffffffff")
        self.assertEqual(trace.parse_event(line, "mhi1")["device_ee"], "0xffffffff")
        self.assertIsNone(trace.parse_event(line, "mhi0"))

    def test_control_event_discards_pointers_and_process_name(self):
        line = "private-process-3 [002] .... 41.101: mhi_ctrl_event: mhi1: TRE: 0xdeadbeef TRE buf: 0xcafebabe DWORD0: 0x00000002 DWORD1: 0x00210000 State: M0"
        item = trace.parse_event(line, "mhi1")
        self.assertEqual(item["dword0"], 2)
        self.assertEqual((item["dword1"] >> 16) & 255, 0x21)
        for private in ("deadbeef", "cafebabe", "private-process"):
            self.assertNotIn(private, json.dumps(item))

    def test_transition_and_unknown_record(self):
        item = trace.parse_event(
            "worker-0 [001] .... 41.101: mhi_pm_st_transition: mhi1: Handling state transition: DISABLE (DESTROY DEVICE)",
            "mhi1",
        )
        self.assertEqual(item["transition"], "DISABLE (DESTROY DEVICE)")
        self.assertIsNone(trace.parse_event("unrelated output", "mhi1"))
        with self.assertRaises(ValueError):
            trace.parse_event(
                "task-1 [001] .... 41.101: mhi_intvec_states: mhi1: malformed", "mhi1"
            )

    def exercise(self, mode):
        with tempfile.TemporaryDirectory(
            dir=os.environ.get("TMPDIR", "/dev/shm")
        ) as temporary:
            root = Path(temporary)
            instance = root / "instance"
            instance.mkdir()
            for name in ("tracing_on", "trace_clock", "buffer_size_kb"):
                (instance / name).touch()
            for event in trace.EVENTS:
                directory = instance / "events/mhi_host" / event
                directory.mkdir(parents=True)
                (directory / "enable").write_text("0")
                (directory / "filter").touch()
            gpio = root / "gpio"
            gpio.write_text(GPIO if mode != "bad_gpio" else "missing")
            reader, writer = os.pipe2(os.O_NONBLOCK)
            received = []
            ready_count = []

            def ready():
                ready_count.append(1)
                if mode == "bad_ready":
                    raise RuntimeError("Notification failed")
                data = b"worker-0 [001] .... 41.101: mhi_pm_st_transition: mhi1: Handling state transition: MISSION MODE\n"
                if mode == "bad_event":
                    data = data.replace(
                        b"Handling state transition: MISSION MODE", b"bad"
                    )
                os.write(writer, data)

            def stopped():
                return mode == "cancelled" or any(
                    x["event"] == "mhi_pm_st_transition" for x in received
                )

            try:
                with patch.object(trace.os, "open", side_effect=lambda *args: os.dup(reader)):
                    if mode.startswith("bad_"):
                        with self.assertRaises((ValueError, IndexError, RuntimeError)):
                            trace.observe(
                                instance,
                                1,
                                received.append,
                                stopped,
                                ready,
                                gpio,
                                "mhi1",
                            )
                    else:
                        trace.observe(
                            instance,
                            0 if mode == "timeout" else 1,
                            received.append,
                            stopped,
                            ready,
                            gpio,
                            "mhi1",
                        )
            finally:
                os.close(reader)
                os.close(writer)
            self.assertEqual((instance / "tracing_on").read_text(), "0")
            for event in trace.EVENTS:
                self.assertEqual(
                    (instance / "events/mhi_host" / event / "enable").read_text(), "0"
                )
            if mode == "normal":
                self.assertEqual(received[-2]["transition"], "MISSION MODE")
            if mode == "bad_gpio":
                self.assertEqual(ready_count, [])

    def test_observation_and_cleanup_boundaries(self):
        for mode in (
            "normal",
            "timeout",
            "cancelled",
            "bad_gpio",
            "bad_ready",
            "bad_event",
        ):
            with self.subTest(mode=mode):
                self.exercise(mode)


unittest.main()

import importlib.util
import inspect
import errno
import json
import os
from pathlib import Path
import socket
import tempfile
import unittest
from unittest.mock import patch

import kernel_log as kmsg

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
    def test_pmic_boundaries_are_optional_and_exact(self):
        boundaries = {"instantnoodle_sdx55_reset_get", "instantnoodle_sdx55_reset_apply",
                      "instantnoodle_sdx55_reset_put", "instantnoodle_sdx55_reset_sequence.constprop.0",
                      "instantnoodle_sdx55_warm_reset", "mhi_pci_recovery_offline_effect"}
        available = "\n".join(trace.RECOVERY_FUNCTIONS | boundaries | {
            "devkmsg_read", "instantnoodle_sdx55_poll", "instantnoodle_sdx55_reset_apply_extra"})
        chosen = set(trace.capture_functions(available, recovery=True))
        self.assertTrue(boundaries <= chosen)
        self.assertNotIn("instantnoodle_sdx55_poll", chosen)
        self.assertNotIn("instantnoodle_sdx55_reset_apply_extra", chosen)
        self.assertEqual(trace.capture_functions(available, recovery=False), ("devkmsg_read",))
        legacy = "\n".join(trace.RECOVERY_FUNCTIONS | {"devkmsg_read"})
        self.assertTrue(trace.RECOVERY_FUNCTIONS <= set(trace.capture_functions(legacy, recovery=True)))

    def test_pmic_delay_keeps_only_the_reset_caller(self):
        prefix = "private-task-91 [002] ..... 41.101: msleep <-"
        for caller in ("instantnoodle_sdx55_reset_sequence", "instantnoodle_sdx55_reset_apply.constprop.0"):
            item = trace.parse_function_event(prefix + caller, {"msleep"})
            self.assertEqual(item, {"event": "recovery_function", "kernel_monotonic": 41.101,
                                   "pid": 91, "function": "msleep", "caller": caller})
        self.assertIsNone(trace.parse_function_event(prefix + "instantnoodle_sdx55_poll", {"msleep"}))

    def test_boot_change_refuses_capture_instead_of_adopting_the_new_boot(self):
        if not hasattr(trace, "validate_boot"):
            self.fail("The capture has no expected-boot admission gate")
        expected = "11111111-1111-4111-8111-111111111111"
        trace.validate_boot(expected, expected)
        for current in ("22222222-2222-4222-8222-222222222222", "", "invalid"):
            with self.subTest(current=current), self.assertRaises(RuntimeError):
                trace.validate_boot(expected, current)

    def test_required_reset_callback_cannot_be_missing_from_the_trace_filter(self):
        if not hasattr(trace, "capture_functions"):
            self.fail("Capture does not verify the actual reset callback is traceable")
        available = "\n".join([
            "devkmsg_read", "msleep", "unrelated_private_function",
            "mhi_recovery_request_generation [mhi]",
            "mhi_recovery_irq_quiesce [mhi]", "mhi_recovery_publish_dma [mhi]",
            "mhi_pci_recovery_run_mode [mhi_pci_generic]",
            "mhi_pci_recovery_before_effect [mhi_pci_generic]",
            "mhi_pci_recovery_start [mhi_pci_generic]", "qcom_pcie_recovery_begin",
        ])
        chosen = trace.capture_functions(available, recovery=True)
        self.assertIn("mhi_pci_recovery_before_effect", chosen)
        self.assertIn("devkmsg_read", chosen)
        self.assertNotIn("unrelated_private_function", chosen)
        with self.assertRaises(RuntimeError):
            trace.capture_functions(available.replace("mhi_pci_recovery_before_effect", "absent"), recovery=True)
        self.assertEqual(trace.capture_functions("devkmsg_read", recovery=False), ("devkmsg_read",))

    def test_controller_boundaries_share_the_function_trace_clock(self):
        boundaries = {
            "qcom_pcie_link_up", "qcom_pcie_retained_gate_config.constprop.0",
            "qcom_pcie_retained_cycle", "__qcom_pcie_retained_diagnostic",
            "mhi_pci_recovery_apply_effect",
        }
        available = "\n".join(trace.RECOVERY_FUNCTIONS | boundaries | {
            "devkmsg_read", "qcom_pcie_unrelated", "qcom_pcie_link_up_extra",
        })
        chosen = set(trace.capture_functions(available, recovery=True))
        self.assertTrue(boundaries <= chosen)
        self.assertNotIn("qcom_pcie_unrelated", chosen)
        self.assertNotIn("qcom_pcie_link_up_extra", chosen)
        self.assertEqual(trace.capture_functions(available, recovery=False), ("devkmsg_read",))

    def test_function_event_retains_the_call_boundary_without_task_names(self):
        if not hasattr(trace, "parse_function_event"):
            self.fail("Recovery function entries are not observable")
        line = " private-task-80166 [007] ..... 71370.769272: devkmsg_read <-vfs_read"
        self.assertEqual(trace.parse_function_event(line, {"devkmsg_read"}), {
            "event": "recovery_function", "kernel_monotonic": 71370.769272,
            "pid": 80166, "function": "devkmsg_read", "caller": "vfs_read",
        })
        self.assertIsNone(trace.parse_function_event(line, {"unrelated"}))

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
            for name in ("tracing_on", "trace_clock", "buffer_size_kb", "set_ftrace_filter"):
                (instance / name).touch()
            (instance / "current_tracer").write_text("nop")
            for event in trace.EVENTS:
                directory = instance / "events/mhi_host" / event
                directory.mkdir(parents=True)
                (directory / "enable").write_text("0")
                (directory / "filter").touch()
            gpio = root / "gpio"
            gpio.write_text(GPIO if mode != "bad_gpio" else "missing")
            reader, writer = os.pipe2(os.O_NONBLOCK)
            kernel_reader, kernel_writer = socket.socketpair(type=socket.SOCK_DGRAM)
            kernel_reader.setblocking(False)
            self.addCleanup(kernel_reader.close)
            self.addCleanup(kernel_writer.close)
            kernel_fds = []
            trace_fds = []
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
                if mode in ("functions", "kernel", "busy_cleanup"):
                    self.assertEqual((instance / "current_tracer").read_text(), "function")
                    self.assertEqual((instance / "set_ftrace_filter").read_text(), "devkmsg_read")
                    data += f"private-task-{os.getpid()} [007] ..... 71370.769272: devkmsg_read <-vfs_read\n".encode()
                if mode == "kernel":
                    kernel_writer.send(b"1,42,71370769272,-;Kernel panic - not syncing: private\n")
                    kernel_writer.send(b"3,43,71370769273,-;mhi-pci-generic 0002:01:00.0: "
                                       b"PCI liveness check: generation=3 config_read=1 config_result=134 "
                                       b"vendor=0xffff ee=1 pm=0x4 blocked=0 initializing=0\n")
                    kernel_writer.send(b"7,44,71370769274,-;qcom-pcie 1c10000.pcie: "
                                       b"link check: PCIe capability=0x70 LNKSTA=0x42\n")
                    kernel_writer.send(b"3,45,71370769275,-;mhi-pci-generic 0002:01:00.0: Device died\n")
                os.write(writer, data)

            def stopped():
                if mode == "kernel":
                    return {"kernel-fault", "pci-liveness", "pcie-link", "pci-health-failure",
                            "capture_verified"} <= {x["event"] for x in received}
                return mode == "cancelled" or any(
                    x["event"] == "mhi_pm_st_transition" for x in received
                )

            try:
                def open_kernel_reader():
                    descriptor = os.dup(kernel_reader.fileno())
                    kernel_fds.append(descriptor)
                    return descriptor

                def open_trace_reader(*_args):
                    descriptor = os.dup(reader)
                    trace_fds.append(descriptor)
                    return descriptor

                original_write = Path.write_text

                def kernel_write(path, value, *args, **kwargs):
                    if mode == "busy_cleanup" and path == instance / "current_tracer" and value == "nop":
                        # Real tracefs rejects changing tracer while trace_pipe
                        # still owns its iterator. The ordinary files fixture
                        # otherwise cannot reproduce that kernel API boundary.
                        for fd in trace_fds:
                            try:
                                os.fstat(fd)
                            except OSError:
                                continue
                            raise OSError(errno.EBUSY, "Trace iterator remains open")
                    return original_write(path, value, *args, **kwargs)

                with patch.object(trace.os, "open", side_effect=open_trace_reader), \
                     patch.object(kmsg, "open_reader", side_effect=open_kernel_reader, create=True), \
                     patch.object(Path, "write_text", kernel_write):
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
                            **({"functions": ("devkmsg_read",)} if mode in ("functions", "kernel", "busy_cleanup") else {}),
                            **({"kernel_log": True} if mode == "kernel" else {}),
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
            if mode in ("functions", "kernel", "busy_cleanup"):
                self.assertTrue(any(x.get("function") == "devkmsg_read" for x in received))
                self.assertEqual((instance / "current_tracer").read_text(), "nop")
                self.assertEqual((instance / "set_ftrace_filter").read_text(), "")
            if mode == "kernel":
                self.assertEqual((instance / "trace_clock").read_text(), "mono")
                clocks = [x for x in received if x["event"] == "clock_sources"]
                self.assertEqual(clocks, [{
                    "event": "clock_sources", "trace_clock": "mono",
                    "kernel_log_clock": "local_clock", "synchronized": False,
                }])
                self.assertTrue(any(x.get("kind") == "panic" for x in received))
                self.assertTrue(any(x["event"] == "capture_verified" for x in received))
                self.assertTrue({"pci-liveness", "pcie-link", "pci-health-failure"}
                                <= {x["event"] for x in received})
                self.assertNotIn("private", str(received))
                for fd in kernel_fds:
                    with self.assertRaises(OSError):
                        os.fstat(fd)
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

    def test_function_capture_and_filter_cleanup_use_the_owned_instance(self):
        if "functions" not in inspect.signature(trace.observe).parameters:
            self.fail("The recorder does not enable or clean up isolated function capture")
        self.exercise("functions")

    def test_kernel_fault_and_self_probe_are_streamed_before_cleanup(self):
        if "kernel_log" not in inspect.signature(trace.observe).parameters:
            self.fail("Kernel faults do not share the independently streamed trace")
        self.exercise("kernel")

    def test_trace_iterator_closes_before_changing_the_tracer(self):
        try:
            self.exercise("busy_cleanup")
        except OSError as error:
            self.fail(f"Real tracefs cleanup is still busy: errno {error.errno}")


unittest.main()

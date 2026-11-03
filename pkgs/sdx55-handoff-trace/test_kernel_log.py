"""Exercise the real kmsg parser and stream using disposable file descriptors."""

import importlib.util
import os
from pathlib import Path
import tempfile
import unittest


class KernelLogTest(unittest.TestCase):
    def test_pmic_reset_keeps_only_typed_generations_and_result(self):
        log = self.implementation()
        for source, target, result in ((1, 2, 0), (2, 3, -5), (2**64 - 2, 2**64 - 1, -2147483648)):
            body = ("instantnoodle-sdx55-lifecycle sdx55-lifecycle: retained PMIC reset "
                    f"source={source} target={target} result={result}")
            with self.subTest(source=source, result=result):
                self.assertEqual(log.parse_record(b"6,45,459359086,-;" + body.encode()), {
                    "event": "pmic-reset", "sequence": 45,
                    "kernel_monotonic_us": 459359086,
                    "source_generation": source, "target_generation": target,
                    "result": result,
                })

    def test_pmic_reset_rejects_foreign_extra_or_out_of_range_contents(self):
        log = self.implementation()
        body = ("instantnoodle-sdx55-lifecycle sdx55-lifecycle: retained PMIC reset "
                "source=1 target=2 result=0")
        for invalid in (
            body + " private-data", body.replace("sdx55-lifecycle:", "foreign:"),
            body.replace("instantnoodle-sdx55-lifecycle ", "foreign "),
            body.replace("source=1", f"source={2**64}"),
            body.replace("target=2", f"target={2**64}"),
            body.replace("source=1", "source=-1"),
            body.replace("result=0", "result=2147483648"),
            body.replace("result=0", "result=-2147483649"),
            body.replace("target=2", "target=not-a-number"),
        ):
            with self.subTest(invalid=invalid):
                self.assertIsNone(log.parse_record(b"6,45,1,-;" + invalid.encode()))

    def implementation(self):
        path = Path(__file__).with_name("kernel_log.py")
        if not path.is_file():
            self.fail("The boot-bound kernel log reader is not implemented")
        spec = importlib.util.spec_from_file_location("kernel_log", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

    def test_liveness_failure_keeps_typed_read_result_and_generation(self):
        log = self.implementation()
        for read, result, vendor, blocked, initializing in (
            (1, 0, 0xffff, 0, 0), (1, 0, 0, 0, 0),
            (1, 134, 0x17cb, 0, 0), (0, -108, 0, 1, 0),
            (0, -108, 0, 0, 1),
        ):
            body = ("mhi-pci-generic 0002:01:00.0: PCI liveness check: "
                    f"generation=3 config_read={read} config_result={result} "
                    f"vendor={hex(vendor) if vendor else '0'} ee=1 pm=0x4 blocked={blocked} "
                    f"initializing={initializing}")
            with self.subTest(body=body):
                self.assertEqual(log.parse_record(b"3,42,459359083,-;" + body.encode()), {
                    "event": "pci-liveness", "sequence": 42,
                    "kernel_monotonic_us": 459359083, "generation": 3,
                    "config_read": bool(read), "config_result": result,
                    "vendor": vendor, "ee": 1, "pm": 4,
                    "blocked": bool(blocked), "initializing": bool(initializing),
                })

    def test_pcie_link_and_health_boundary_keep_only_fixed_metadata(self):
        log = self.implementation()
        for status in (0, 0x42, 0x2042):
            body = ("qcom-pcie 1c10000.pcie: link check: PCIe capability=0x70 "
                    f"LNKSTA={hex(status) if status else '0'}")
            self.assertEqual(log.parse_record(b"7,43,459359084,-;" + body.encode()), {
                "event": "pcie-link", "sequence": 43,
                "kernel_monotonic_us": 459359084,
                "capability": 0x70, "link_status": status,
            })
        self.assertEqual(log.parse_record(
            b"3,44,459359085,-;mhi-pci-generic 0002:01:00.0: Device died"), {
                "event": "pci-health-failure", "sequence": 44,
                "kernel_monotonic_us": 459359085,
            })

    def test_liveness_and_link_reject_foreign_malformed_or_extra_payload(self):
        log = self.implementation()
        body = ("mhi-pci-generic 0002:01:00.0: PCI liveness check: generation=3 "
                "config_read=1 config_result=0 vendor=0 ee=1 pm=0x4 blocked=0 initializing=0")
        link = "qcom-pcie 1c10000.pcie: link check: PCIe capability=0x70 LNKSTA=0"
        for invalid in (
            body + " private-data", body.replace("0002:", "0001:"),
            body.replace("generation=3", f"generation={2**64}"),
            body.replace("config_read=1", "config_read=2"),
            body.replace("vendor=0", "vendor=0x10000"),
            link + " private-data", link.replace("1c10000", "1c00000"),
            link.replace("LNKSTA=0", "LNKSTA=0x10000"),
            "mhi-pci-generic 0002:01:00.0: Device died private-data",
        ):
            with self.subTest(invalid=invalid):
                self.assertIsNone(log.parse_record(b"3,42,1,-;" + invalid.encode()))

    def test_fatal_categories_keep_no_free_form_payload(self):
        log = self.implementation()
        for body, kind in (
            (b"Internal error: Oops: private-text", "oops"),
            (b"Kernel panic - not syncing: private-text", "panic"),
            (b"SError Interrupt on CPU0, code 0xbf000002", "serror"),
            (b"watchdog: BUG: soft lockup - private-task", "soft-lockup"),
        ):
            with self.subTest(kind=kind):
                self.assertEqual(log.parse_record(b"1,42,123456,-;" + body + b"\n"), {
                    "event": "kernel-fault", "sequence": 42,
                    "kernel_monotonic_us": 123456, "kind": kind,
                })

    def test_fault_drops_addresses_and_free_form_text(self):
        log = self.implementation()
        record = (b"1,43,123457,-;Unable to handle kernel NULL pointer dereference "
                  b"at virtual address 0000000000000348 private-adjacent-text\n")
        self.assertEqual(log.parse_record(record), {
            "event": "kernel-fault", "sequence": 43,
            "kernel_monotonic_us": 123457, "kind": "memory-fault",
        })

    def test_fault_frame_keeps_symbol_and_offset_without_memory_addresses(self):
        log = self.implementation()
        record = (b"7,44,123458,-;pc : mhi_pci_recovery_before_effect"
                  b"+0x134/0x170 [mhi_pci_generic]\n")
        self.assertEqual(log.parse_record(record), {
            "event": "kernel-frame", "sequence": 44,
            "kernel_monotonic_us": 123458, "register": "pc",
            "function": "mhi_pci_recovery_before_effect", "offset": 308,
            "size": 368, "module": "mhi_pci_generic",
        })

    def test_unrelated_private_and_malformed_records_are_not_retained(self):
        log = self.implementation()
        for record in (
            b"6,1,2,-;unrelated private content\n",
            b"bad header;Kernel panic - not syncing: secret\n",
            b"6,1,2,-;mhi-pci-generic 0000:01:00.0: recovery-trace "
            b"stage=soc-reset-begin generation=1 result=0\n",
            b"6,1,2,-;mhi-pci-generic 0002:01:00.0: recovery-trace "
            b"stage=soc-reset-begin generation=1 result=0 ICCID=private\n",
            b"6,1,2,-;mhi-pci-generic 0002:01:00.0: recovery-trace "
            b"stage=unrecognized generation=1 result=0\n",
        ):
            with self.subTest(record=record):
                self.assertIsNone(log.parse_record(record))

    def test_reader_starts_after_existing_data_without_writing_the_source(self):
        log = self.implementation()
        if not hasattr(log, "open_reader"):
            self.fail("The private forward-only kernel reader is missing")
        with tempfile.TemporaryDirectory() as root:
            source = Path(root) / "kmsg-fixture"
            source.write_bytes(b"old private record\n")
            descriptor = log.open_reader(source)
            try:
                self.assertEqual(os.read(descriptor, 8192), b"")
                with source.open("ab") as stream:
                    stream.write(b"new record\n")
                self.assertEqual(os.read(descriptor, 8192), b"new record\n")
                with self.assertRaises(OSError):
                    os.write(descriptor, b"must not be allowed")
            finally:
                os.close(descriptor)
            self.assertEqual(source.read_bytes(), b"old private record\nnew record\n")


if __name__ == "__main__":
    unittest.main()

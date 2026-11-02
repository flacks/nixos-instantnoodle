"""Exercise the real kmsg parser and stream using disposable file descriptors."""

import importlib.util
import os
from pathlib import Path
import tempfile
import unittest


class KernelLogTest(unittest.TestCase):
    def implementation(self):
        path = Path(__file__).with_name("kernel_log.py")
        if not path.is_file():
            self.fail("The boot-bound kernel log reader is not implemented")
        spec = importlib.util.spec_from_file_location("kernel_log", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        return module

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

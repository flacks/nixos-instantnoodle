"""Prove recovered runtime readiness from ACKs in one live invocation."""

import json
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

import boot


def missed_log():
    return (
        "runtime module advertised uptime_ms=11000 service=4096 version=3 node=1 port=16405 "
        "file_size=605940 sha256=" + boot.MODULE_SHA256 + "\n"
        "runtime window expired module_requests=0 server_check=1 hw_ack=1 sw_ack=1 listener_empty=1\n"
        "runtime closed checks=1 reads=5 packets=24 wire_bytes=488 "
        "request_filesystem_ops=0 uptime_ms=131073\n"
    )


def module_log():
    log = (
        "runtime module advertised uptime_ms=100000 sha256=" + boot.MODULE_SHA256 + "\n"
    )
    for seek, size in sorted(boot.MODULE_RANGES):
        log += "request opcode=1 path=" + boot.MODULE + " bytes=100\n"
        log += f"RRQ accepted seek={seek} length={size} block=512 window=1 timeoutms=1000\n"
        log += f"RRQ result=1 acked_blocks=1 acked_bytes={size} sent_through_block=1 wire_remaining=1\n"
    return log


class AcknowledgmentTests(unittest.TestCase):
    def test_complete_requested_ranges(self):
        self.assertTrue(boot.runtime_acknowledged(module_log()))

    def test_missing_short_failed_and_wrong_file_reads(self):
        for log in (
            module_log().replace("acked_bytes=52 ", "acked_bytes=51 "),
            module_log().replace("RRQ result=1", "RRQ result=2"),
            module_log().replace(boot.MODULE, "/other/file"),
            module_log().split("request opcode=")[0],
        ):
            with self.subTest(log=log[:50]):
                self.assertFalse(boot.runtime_acknowledged(log))

    def test_duplicate_or_wrong_module_advertisements(self):
        for log in (
            module_log().replace(boot.MODULE_SHA256, "f" * 64),
            module_log() + module_log(),
        ):
            with self.subTest(log=log[:50]), self.assertRaises(boot.BootFailure):
                boot.runtime_acknowledged(log)


class RuntimeTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name)
        self.kernel = self.root / "kernel"
        self.kernel.mkdir()
        self.image = self.kernel / "Image.gz"
        self.image.touch()
        self.boot_id = self.root / "boot"
        self.boot_id.write_text("fixture")
        self.receipt = {
            "boot": "fixture",
            "kernel": str(self.kernel),
            "method": "rc2-power-cycle",
            "phase": "Mission confirmed",
        }
        (self.root / "reset-attempt.json").write_text(json.dumps(self.receipt))

    def run_ready(self, fault=None):
        calls = 0

        def paths(value):
            mapping = {
                "/proc/sys/kernel/random/boot_id": self.boot_id,
                "/run/booted-system/kernel": self.image,
            }
            return mapping.get(str(value), Path(value))

        def command(argv):
            nonlocal calls
            if argv[0] == "systemctl":
                calls += 1
                invocation = ("b" if fault == "generation" and calls > 1 else "a") * 32
                pid = "0" if fault == "stopped" else "42"
                return (
                    "InvocationID="
                    + invocation
                    + "\nMainPID="
                    + pid
                    + "\nActiveState=activating"
                )
            self.assertIn("_SYSTEMD_INVOCATION_ID=" + "a" * 32, argv)
            if fault == "receipt-changed":
                (self.root / "reset-attempt.json").write_text(
                    json.dumps(dict(self.receipt, boot="changed"))
                )
            return (
                module_log().split("request opcode=")[0]
                if fault == "missing-ack"
                else module_log()
            )

        ticks = iter([0, 50])
        with (
            patch.object(boot, "STATE", self.root),
            patch.object(boot, "KERNEL", str(self.kernel)),
            patch.object(boot, "Path", side_effect=paths),
            patch.object(boot, "read_command", side_effect=command),
            patch.object(boot.time, "monotonic", side_effect=lambda: next(ticks, 50)),
            patch.object(boot.time, "sleep"),
        ):
            boot.runtime_ready()

    def test_readiness_is_published_after_acks(self):
        self.run_ready()
        result = json.loads((self.root / "runtime-ready.json").read_text())
        self.assertEqual(result["provider"], "a" * 32)
        self.assertEqual(result["acknowledged_bytes"], 603100)
        with self.assertRaises(FileExistsError):
            self.run_ready()

    def test_uncertain_provider_or_receipt_never_publishes_ready(self):
        for fault in ("missing-ack", "generation", "stopped", "receipt-changed"):
            with self.subTest(fault=fault):
                (self.root / "reset-attempt.json").write_text(json.dumps(self.receipt))
                with self.assertRaises(boot.BootFailure):
                    self.run_ready(fault)
                self.assertFalse((self.root / "runtime-ready.json").exists())

    def test_stale_or_incomplete_reset_is_not_ready(self):
        for field, value in (
            ("boot", "old"),
            ("kernel", "/other/kernel"),
            ("method", "pci-bus"),
            ("phase", "admitted"),
        ):
            with self.subTest(field=field):
                (self.root / "reset-attempt.json").write_text(
                    json.dumps(dict(self.receipt, **{field: value}))
                )
                with self.assertRaises(boot.BootFailure):
                    self.run_ready()
                self.assertFalse((self.root / "runtime-ready.json").exists())

    def test_ordinary_startup_keeps_existing_policy(self):
        (self.root / "reset-attempt.json").unlink()
        with (
            patch.object(boot, "STATE", self.root),
            patch.object(boot.time, "sleep") as delay,
        ):
            boot.runtime_ready()
        delay.assert_called_once_with(10)


if __name__ == "__main__":
    unittest.main()

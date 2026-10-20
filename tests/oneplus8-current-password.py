"""Check private key-fd framing and cleanup without a handset or real key."""

import fcntl
import hashlib
import os
import runpy
import unittest
from pathlib import Path

SOURCE = Path(os.environ["ONEPLUS8_MIGRATION_WORKERS"]) / "current-password.py"

launcher = runpy.run_path(str(SOURCE))
Stop = launcher["Stop"]
KEY = b"K" * 32
ENVELOPE = bytes(76) + hashlib.sha256(KEY).digest() + bytes(400)
ENVELOPE_BYTES = len(ENVELOPE)


class Provider:
    def __init__(self, data=KEY, write_size=ENVELOPE_BYTES, chunks=(7, 9, 16)):
        self.data = data
        self.write_size = write_size
        self.chunks = list(chunks)
        self.writes = 0
        self.views = []

    def write(self, descriptor, data):
        assert descriptor == 123 and data == ENVELOPE
        self.writes += 1
        return self.write_size

    def readv(self, descriptor, buffers):
        assert descriptor == 123 and len(buffers) == 1
        target = buffers[0]
        self.views.append(target)
        limit = self.chunks.pop(0) if self.chunks else len(target)
        count = min(len(target), len(self.data), limit)
        target[:count] = self.data[:count]
        self.data = self.data[count:]
        return count


class Tests(unittest.TestCase):
    def release(self, provider):
        return launcher["sealed_current_key"](
            123, ENVELOPE, write=provider.write, readv=provider.readv
        )

    def check_zeroed(self, provider):
        for view in provider.views:
            self.assertEqual(bytes(view), bytes(len(view)))

    def test_fragmented_read_produces_sealed_anonymous_fd(self):
        provider = Provider()
        descriptor = self.release(provider)
        try:
            self.assertEqual(provider.writes, 1)
            self.assertEqual(os.fstat(descriptor).st_size, 32)
            self.assertTrue(
                os.readlink(f"/proc/self/fd/{descriptor}").startswith("/memfd:")
            )
            self.assertEqual(os.pread(descriptor, 32, 0), KEY)
            seals = (
                fcntl.F_SEAL_SEAL
                | fcntl.F_SEAL_WRITE
                | fcntl.F_SEAL_GROW
                | fcntl.F_SEAL_SHRINK
            )
            self.assertEqual(fcntl.fcntl(descriptor, fcntl.F_GET_SEALS), seals)
            with self.assertRaises(PermissionError):
                os.pwrite(descriptor, b"x", 0)
            self.check_zeroed(provider)
        finally:
            os.close(descriptor)

    def test_short_write_never_retries_or_reads(self):
        provider = Provider(write_size=len(ENVELOPE) - 1)
        with self.assertRaisesRegex(Stop, "no retry"):
            self.release(provider)
        self.assertEqual(provider.writes, 1)
        self.assertEqual(provider.views, [])

    def test_empty_response_rejected(self):
        provider = Provider(data=b"")
        with self.assertRaisesRegex(Stop, "read incomplete"):
            self.release(provider)
        self.assertEqual(provider.writes, 1)
        self.check_zeroed(provider)

    def test_truncated_key_rejected_and_zeroed(self):
        provider = Provider(data=KEY[:-1])
        with self.assertRaisesRegex(Stop, "read incomplete"):
            self.release(provider)
        self.check_zeroed(provider)

    def test_extra_byte_rejected_and_zeroed(self):
        provider = Provider(data=KEY + b"x")
        with self.assertRaisesRegex(Stop, "exceeded expected"):
            self.release(provider)
        self.check_zeroed(provider)

    def test_wrong_key_rejected_and_zeroed(self):
        provider = Provider(data=b"X" * 32)
        with self.assertRaisesRegex(Stop, "validation failed"):
            self.release(provider)
        self.check_zeroed(provider)

    def test_provider_error_does_not_retry(self):
        provider = Provider()

        def fail(descriptor, data):
            provider.writes += 1
            raise OSError("Synthetic provider failure")

        with self.assertRaises(OSError):
            launcher["sealed_current_key"](
                123, ENVELOPE, write=fail, readv=provider.readv
            )
        self.assertEqual(provider.writes, 1)
        self.assertEqual(provider.views, [])

    def test_inspection_boot_change_stops_before_provider(self):
        # Failure occurs before any backing image/firmware/key-provider access.
        from unittest.mock import patch

        with (
            patch.dict(
                launcher["inspect"].__globals__, command=lambda *args: "phone-one"
            ),
            self.assertRaisesRegex(Stop, "Boot changed"),
        ):
            launcher["inspect"](
                {
                    "host": "phone-one",
                    "password_count": 2,
                    "boot_id": "synthetic-other-boot",
                }
            )


if __name__ == "__main__":
    unittest.main()

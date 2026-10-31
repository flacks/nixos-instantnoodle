"""Exercise the real encoder boundary, event fd and one-write command contract."""

from dataclasses import FrozenInstanceError
import errno
import json
import os
from pathlib import Path
import select
import tempfile
import unittest
from unittest.mock import Mock, patch

from kernel_control import (
    Action,
    ActionReplyLost,
    ProtocolError,
    RuntimeStatus,
    StatusFile,
    UnavailableStatus,
    encode_action,
    parse_status,
    write_action,
)

SAMPLES = json.loads(
    (Path(__file__).parent / "testdata/kernel-status-v1.json").read_text()
)["cases"]


def raw(value):
    return (json.dumps(value) + "\n").encode()


class DecoderTests(unittest.TestCase):
    def test_actual_c_encoder_snapshots(self):
        for name, value in SAMPLES.items():
            with self.subTest(name=name):
                status = parse_status(raw(value))
                self.assertEqual(status.generation, value["generation"])
                self.assertEqual(status.context_generation, value["context_generation"])
                self.assertEqual(status.phase, value["phase"])
                self.assertEqual(status.runtime, value["runtime"])
                if name == "no-runtime":
                    self.assertIsInstance(status, UnavailableStatus)
                else:
                    self.assertIsInstance(status, RuntimeStatus)
                    self.assertEqual(status.transport_ready, name == "ready")

    def test_malformed_oversized_non_ascii_and_duplicate_keys(self):
        for value in (b"", b"[]", b"null", b"{", b" " * 4097,
                      b"{\xff}", b'{"version":1,"version":1}'):
            with self.subTest(value=value[:30]), self.assertRaises(ProtocolError):
                parse_status(value)

    def test_exact_schema_and_types(self):
        changes = [
            ("version", 2), ("version", True), ("runtime", 1),
            ("generation", True), ("generation", 1.0),
            ("generation", -1), ("generation", 1 << 64),
            ("context_generation", 0), ("source_generation", "0"),
            ("phase", "serving"), ("blocked", 0),
            ("bhi_bytes", -1), ("pm_refs", 4), ("result", -(1 << 31) - 1),
            ("abort_result", 1 << 31), ("pointer", "0x1234"),
        ]
        for key, value in changes:
            with self.subTest(key=key, value=value), self.assertRaises(ProtocolError):
                parse_status(raw(dict(SAMPLES["booting"], **{key: value})))
        for key in SAMPLES["booting"]:
            value = dict(SAMPLES["booting"])
            del value[key]
            with self.subTest(missing=key), self.assertRaises(ProtocolError):
                parse_status(raw(value))

    def test_unavailable_is_explicit_and_cannot_invent_generation(self):
        for changes in ({"generation": 1}, {"context_generation": 1},
                        {"source_generation": 1}, {"phase": "booting"},
                        {"transport_ready": True}):
            with self.subTest(changes=changes), self.assertRaises(ProtocolError):
                parse_status(raw(dict(SAMPLES["no-runtime"], **changes)))

    def test_ready_requires_current_mission_and_open_admission(self):
        changes = [
            {"phase": "booting"}, {"context_generation": 2},
            {"power_up_generation": 0}, {"blocked": True},
            {"requested": True}, {"initializing": True}, {"detached": True},
            {"core_registered": False}, {"irqs_registered": False},
            {"irqs_enabled": False},
        ]
        for change in changes:
            with self.subTest(change=change), self.assertRaises(ProtocolError):
                parse_status(raw(dict(SAMPLES["ready"], **change)))
        # A conservative unavailable receipt must remain observable.
        self.assertFalse(parse_status(raw(dict(SAMPLES["ready"], transport_ready=False))).transport_ready)

    def test_retiring_epoch_is_distinct_from_current_context(self):
        status = parse_status(raw(dict(SAMPLES["booting"], generation=2,
            context_generation=1, source_generation=1, phase="old-retired")))
        self.assertEqual((status.generation, status.context_generation), (2, 1))
        with self.assertRaises(FrozenInstanceError):
            status.generation = 3


class DescriptorTests(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.addCleanup(self.work.cleanup)
        self.device = Path(self.work.name)
        self.status = self.device / "operational_recovery_status"
        self.status.write_bytes(raw(SAMPLES["booting"]))
        self.poll = Mock()
        self.poll.poll.return_value = []
        self.poll_patch = patch("kernel_control.select.poll", return_value=self.poll)
        self.poll_patch.start()
        self.addCleanup(self.poll_patch.stop)

    def test_read_rewinds_same_descriptor_and_close_is_balanced(self):
        with StatusFile(self.device) as source:
            descriptor = source.fd
            self.assertEqual(source.read().phase, "booting")
            self.status.write_bytes(raw(SAMPLES["ready"]))
            self.assertTrue(source.read().transport_ready)
            self.poll.register.assert_called_once_with(descriptor, select.POLLPRI | select.POLLERR)
        with self.assertRaises(OSError):
            os.fstat(descriptor)
        source.close()

    def test_poll_uses_priority_events_and_rejects_lost_owner(self):
        with StatusFile(self.device) as source:
            self.assertFalse(source.wait(0))
            for flag in (select.POLLPRI, select.POLLERR):
                self.poll.poll.return_value = [(source.fd, flag)]
                self.assertTrue(source.wait(20))
            for flag in (select.POLLHUP, select.POLLNVAL):
                self.poll.poll.return_value = [(source.fd, flag)]
                with self.assertRaises(ProtocolError):
                    source.wait(20)
            for timeout in (-1, True, 1 << 31):
                with self.assertRaises(ValueError):
                    source.wait(timeout)

    def test_status_leaf_symlink_refused(self):
        target = self.device / "other"
        self.status.rename(target)
        self.status.symlink_to(target)
        with self.assertRaises(OSError) as error:
            StatusFile(self.device)
        self.assertEqual(error.exception.errno, errno.ELOOP)

    def test_failed_poll_registration_closes_owned_descriptor(self):
        self.poll.register.side_effect = RuntimeError("registration failed")
        with patch("kernel_control.os.close", wraps=os.close) as close:
            with self.assertRaises(RuntimeError):
                StatusFile(self.device)
            close.assert_called_once()


class CommandTests(unittest.TestCase):
    def setUp(self):
        self.work = tempfile.TemporaryDirectory()
        self.addCleanup(self.work.cleanup)
        self.device = Path(self.work.name)
        self.control = self.device / "operational_recovery_control"
        self.control.touch()

    def test_exact_bounded_command_and_single_unbuffered_write(self):
        for action, generation in ((Action.START, 1), (Action.RECOVER, (1 << 64) - 1)):
            self.control.write_bytes(b"")
            with patch("kernel_control.os.write", wraps=os.write) as write:
                write_action(self.device, action, generation)
                write.assert_called_once()
            self.assertEqual(self.control.read_bytes(), encode_action(action, generation))
            self.assertLessEqual(len(self.control.read_bytes()), 32)

    def test_bad_actions_and_generations_reject_before_open(self):
        for action, generation in (("reset", 1), ("start", 1), (Action.START, True),
                                   (Action.START, 0), (Action.START, -1),
                                   (Action.START, "1"), (Action.START, 1 << 64)):
            with self.subTest(action=action, generation=generation):
                with patch("kernel_control.os.open") as opened:
                    with self.assertRaises(ValueError):
                        write_action(self.device, action, generation)
                    opened.assert_not_called()

    def test_short_or_failed_reply_never_repeats_write(self):
        for result in (2, OSError(errno.EIO, "ambiguous kernel reply")):
            with self.subTest(result=result):
                values = {"side_effect": result} if isinstance(result, Exception) else {"return_value": result}
                with patch("kernel_control.os.write", **values) as write:
                    with self.assertRaises((ActionReplyLost, OSError)):
                        write_action(self.device, Action.RECOVER, 1)
                    write.assert_called_once()

    def test_control_leaf_symlink_refused(self):
        target = self.device / "other"
        self.control.rename(target)
        self.control.symlink_to(target)
        with self.assertRaises(OSError):
            write_action(self.device, Action.START, 1)
        self.assertEqual(target.read_bytes(), b"")


if __name__ == "__main__":
    unittest.main()

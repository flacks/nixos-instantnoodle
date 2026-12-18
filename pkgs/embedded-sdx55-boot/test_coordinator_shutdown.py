"""Exercise real signal delivery and poll without accessing modem hardware."""

import fcntl
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
import threading
import unittest
from unittest.mock import Mock, patch

import boot
import coordinator
from test_kernel_control import SAMPLES, raw


def exercise_stop(when):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        (root / "operational_recovery_status").write_bytes(raw(SAMPLES["ready"]))
        machine = Mock(notice="ready")
        machine.flow.return_value.phase = "ready"
        # The coordinator must still join an admitted worker before unlocking.
        machine.worker.joined = False

        def finish_worker():
            with (root / "owner.lock").open() as other:
                try:
                    fcntl.flock(other, fcntl.LOCK_EX | fcntl.LOCK_NB)
                except BlockingIOError:
                    machine.worker.joined = True
                else:
                    raise AssertionError("worker lost its owner lock before joining")

        machine.worker.cancel_expired.side_effect = finish_worker
        original = coordinator.StatusFile.wait

        def waiting(source, timeout):
            if timeout != 30_000:
                raise AssertionError("idle poll interval changed")
            if when == "before":
                os.kill(os.getpid(), signal.SIGTERM)
            else:
                threading.Timer(0.05, os.kill, args=(os.getpid(), signal.SIGTERM)).start()
            return original(source, timeout)

        if when == "advance":
            machine.advance.side_effect = lambda: os.kill(os.getpid(), signal.SIGTERM)
        with (
            patch.object(boot, "STATE", root),
            patch.object(boot, "PCI", root),
            patch.object(os, "geteuid", return_value=0),
            patch.object(coordinator, "_notify"),
            patch.object(coordinator, "Machine", return_value=machine),
            patch.object(coordinator.StatusFile, "wait", waiting),
        ):
            coordinator.main()
        machine.advance.assert_called_once()
        machine.worker.cancel_expired.assert_called_once()
        if signal.set_wakeup_fd(-1) != -1:
            raise AssertionError("shutdown leaked the signal wakeup descriptor")


class ShutdownTests(unittest.TestCase):
    def test_stop_before_or_during_idle_poll(self):
        for when in ("advance", "before", "poll"):
            with self.subTest(when=when):
                subprocess.run([sys.executable, "-B", __file__, when], check=True, timeout=4)


if __name__ == "__main__":
    exercise_stop(sys.argv[1])

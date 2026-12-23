"""Exercise the packaged container manager without Binder, LXC or a live phone."""

import argparse
import ast
import logging
from contextlib import suppress
from pathlib import Path
import signal
import subprocess
import sys
import unittest
from unittest.mock import Mock, call, mock_open


class SessionStop(unittest.TestCase):
    def setUp(self):
        tree = ast.parse(Path(sys.argv[1]).read_text())
        functions = [n for n in tree.body if isinstance(n, ast.FunctionDef)]
        self.args = argparse.Namespace(HWBINDER_DRIVER="hwbinder")
        self.helpers = helpers = Mock()
        helpers.lxc.status.return_value = "STOPPED"
        self.tools = tools = Mock(helpers=helpers)
        tools.config.defaults = {"lxc": "/container", "data": "/data"}
        tools.config.tools_src = "/tools"
        tools.config.load.return_value = {"waydroid": {"images_path": "/images"}}
        self.which = Mock(side_effect=lambda cmd: cmd == "waydroid-sensord")
        self.host = host = Mock()
        host.path.ismount.return_value = False
        self.child = Mock()
        self.child.poll.return_value = None
        self.commands = []

        def run(args, command, **kwargs):
            self.commands.append(command[0])
            if command[0] == "pidof":
                raise FileNotFoundError("pidof")
            if command[0] == "waydroid-sensord":
                self.assertEqual(command, ["waydroid-sensord", "/dev/hwbinder"])
                self.assertEqual(kwargs, {"output": "background"})
                return self.child

        helpers.run.user.side_effect = run
        ns = dict(tools=tools, helpers=helpers, actions=Mock(), services=Mock(),
                  suppress=suppress, signal=signal, subprocess=subprocess, os=host,
                  logging=logging, which=self.which, open=mock_open(read_data="config_session"))
        exec(compile(ast.Module(body=functions, type_ignores=[]), "manager", "exec"), ns)
        ns.update(prepare_drivers_once=Mock(), set_permissions=Mock())
        self.start = lambda: ns["do_start"](self.args, {"pid": "42"})
        self.stop = lambda quit_session=True: ns["stop"](self.args, quit_session)

    def assert_released(self):
        self.assertNotIn("session", self.args)
        self.host.kill.assert_called_once_with(42, signal.SIGUSR1)
        self.assertNotIn("pidof", self.commands)
        self.assertNotIn("kill", self.commands)

    def test_no_pidof(self):
        self.start()
        self.helpers.lxc.status.side_effect = ["RUNNING", "STOPPED", "STOPPED"]
        self.stop()
        self.assert_released()
        self.helpers.images.umount_rootfs.assert_called_once_with(self.args)
        self.helpers.mount.umount_all.assert_called_once_with(self.args, "/data")
        self.child.terminate.assert_called_once_with()
        self.child.wait.assert_called_once()
        self.child.kill.assert_not_called()
        self.stop()
        self.assert_released()
        self.child.terminate.assert_called_once_with()
        self.start()
        self.assertEqual(self.commands.count("waydroid-sensord"), 2)

    def test_session_requested_stop(self):
        self.start()
        self.stop(False)
        self.assertNotIn("session", self.args)
        self.host.kill.assert_not_called()
        self.child.terminate.assert_called_once_with()

    def test_no_daemon(self):
        self.which.side_effect = None
        self.which.return_value = False
        self.start()
        self.stop()
        self.assert_released()
        self.assertNotIn("waydroid-sensord", self.commands)

    def test_already_exited(self):
        self.start()
        self.child.poll.return_value = 0
        self.stop()
        self.assert_released()
        self.child.terminate.assert_not_called()
        self.child.kill.assert_not_called()

    def test_unresponsive_child(self):
        self.start()
        self.child.wait.side_effect = [subprocess.TimeoutExpired("sensor", 2), 0]
        self.stop()
        self.assert_released()
        self.child.kill.assert_called_once_with()
        self.assertEqual(self.child.wait.call_args_list, [call(timeout=2), call(timeout=2)])

    def test_sensor_error_does_not_skip_cleanup(self):
        self.start()
        self.child.terminate.side_effect = OSError("sensor exit")
        with self.assertLogs(level="WARNING"):
            self.stop()
        self.assert_released()
        self.helpers.images.umount_rootfs.assert_called_once_with(self.args)

    def test_host_service_failure_still_unmounts(self):
        self.start()
        self.helpers.run.user.side_effect = FileNotFoundError("network helper")
        with self.assertLogs(level="WARNING"):
            self.stop()
        self.assert_released()
        self.helpers.images.umount_rootfs.assert_called_once_with(self.args)

    def test_unmount_failure_releases_stopped_session(self):
        self.start()
        self.helpers.images.umount_rootfs.side_effect = RuntimeError("busy")
        with self.assertLogs(level="WARNING"):
            self.stop()
        self.assert_released()

    def test_failed_lxc_stop_preserves_live_session(self):
        self.start()
        self.helpers.lxc.status.return_value = "RUNNING"
        self.helpers.lxc.stop.side_effect = RuntimeError("still running")
        with self.assertLogs(level="WARNING"):
            self.stop()
        self.assertIn("session", self.args)
        self.host.kill.assert_not_called()
        self.helpers.images.umount_rootfs.assert_not_called()
        self.child.terminate.assert_not_called()

    def test_reap_only_own_child(self):
        # Two identical processes. Only the child returned by the launcher
        # should receive a signal, even when the other process is still live.
        command = [sys.executable, "-c", "import time; time.sleep(60)"]
        def spawn():
            child = subprocess.Popen(command)
            self.addCleanup(child.wait, timeout=5)
            self.addCleanup(child.kill)
            return child

        unrelated = spawn()
        self.child = spawn()
        self.start()
        self.stop()
        self.assert_released()
        self.assertIsNotNone(self.child.returncode)
        self.assertIsNone(unrelated.poll())

    def test_retry_after_startup_error(self):
        self.helpers.lxc.start.side_effect = [RuntimeError("launch"), None]
        with self.assertRaisesRegex(RuntimeError, "launch"):
            self.start()
        self.start()
        self.stop()
        self.assert_released()
        self.assertEqual(self.commands.count("waydroid-sensord"), 1)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])

"""Check the command used for new and existing Waydroid containers."""

import ast
import re
import subprocess
import sys
import tempfile
import unittest
from contextlib import suppress
from pathlib import Path
from types import SimpleNamespace
from unittest.mock import Mock


class ProcessGroups(unittest.TestCase):
    def setUp(self):
        source = ast.parse(Path(sys.argv[1]).read_text())
        start = next(
            node for node in source.body
            if isinstance(node, ast.FunctionDef) and node.name == "start"
        )
        run = Mock()
        ns = {
            "suppress": suppress,
            "os": Mock(),
            "tools": SimpleNamespace(
                config=SimpleNamespace(defaults={"lxc": "/test/lxc"}),
                helpers=SimpleNamespace(run=SimpleNamespace(user=run)),
            ),
            "wait_for_running": Mock(),
            "refresh_camera_nodes": Mock(),
            "refresh_gnss_nodes": Mock(),
        }
        exec(compile(ast.Module(body=[start], type_ignores=[]), "lxc.py", "exec"), ns)
        args = SimpleNamespace(log="/test/log")
        ns["start"](args)
        run.assert_called_once()
        self.command = run.call_args.args[1]

    def test_start_requests_only_payload_cgroups(self):
        command = self.command
        self.assertEqual(command[:6], ["lxc-start", "-P", "/test/lxc", "-F", "-n", "waydroid"])
        self.assertEqual(command[-2:], ["--", "/init"])
        self.assertEqual(command[6:-2:2], ["-s", "-s"])
        self.assertRegex(command[7], r"^lxc\.hook\.pre-mount=/nix/store/[^/]+-waydroid-pid-limit$")
        self.assertEqual(command[9], "lxc.mount.auto=cgroup:rw")

    def test_pre_mount_requires_isolation_before_writing_pid_limit(self):
        hook = Path(self.command[7].split("=", 1)[1]).read_text()
        # Use the packaged guard with a private proc fixture and a fixed kernel.
        script = hook.replace("/proc/", "./proc/")
        script, changed = re.subn(r"^release=.*$", "release=7.3.7", script, flags=re.M)
        self.assertEqual(changed, 1)
        cases = [
            ("valid", None, "0::/", "rw,nsdelegate,memory_recursiveprot"),
            ("host pid", "pid", "0::/", "rw,nsdelegate"),
            ("host cgroup", "cgroup", "0::/", "rw,nsdelegate"),
            ("not root", None, "0::/other", "rw,nsdelegate"),
            ("no delegation", None, "0::/", "rw"),
        ]
        for case, shared, group, options in cases:
            with self.subTest(case=case), tempfile.TemporaryDirectory() as root:
                proc = Path(root) / "proc"
                for pid in ("1", "self"):
                    directory = proc / pid / "ns"
                    directory.mkdir(parents=True)
                    for ns in ("pid", "cgroup"):
                        ident = "1" if ns == shared else pid
                        (directory / ns).symlink_to(f"{ns}:[{ident}]")
                (proc / "self/cgroup").write_text(group + "\n")
                (proc / "self/mountinfo").write_text(
                    f"25 1 0:12 / /sys/fs/cgroup rw - cgroup2 none {options}\n"
                )
                limit = proc / "sys/kernel/pid_max"
                limit.parent.mkdir(parents=True)
                limit.write_text("unchanged")
                result = subprocess.run(["bash", "-c", script], cwd=root, timeout=10)
                self.assertEqual(result.returncode == 0, case == "valid")
                self.assertEqual(limit.read_text(), "65535\n" if case == "valid" else "unchanged")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])

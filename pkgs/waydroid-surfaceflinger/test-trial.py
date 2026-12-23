"""Exercise the packaged LXC launch with a simulated mounted system image."""

import ast
from contextlib import suppress
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import TestCase, main
from unittest.mock import Mock, patch


helper, compositor = sys.argv[1:]


class Trial(TestCase):
    def setUp(self):
        source = ast.parse(Path(helper).read_text())
        start = next(
            node for node in source.body
            if isinstance(node, ast.FunctionDef) and node.name == "start"
        )
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        root = Path(tmp.name).resolve()
        self.original = root / "system/bin/surfaceflinger"
        self.original.parent.mkdir(parents=True)
        self.run = Mock()
        ns = {
            "Path": Path,
            "suppress": suppress,
            "os": Mock(),
            "tools": SimpleNamespace(
                config=SimpleNamespace(defaults={"lxc": "/test/lxc", "rootfs": str(root)}),
                helpers=SimpleNamespace(run=SimpleNamespace(user=self.run)),
            ),
            "wait_for_running": Mock(),
            "refresh_camera_nodes": Mock(),
            "refresh_gnss_nodes": Mock(),
        }
        exec(compile(ast.Module(body=[start], type_ignores=[]), helper, "exec"), ns)
        self.launch = lambda: ns["start"](SimpleNamespace(log="/test/log"))

    def test_reject_unqualified_image(self):
        with self.assertRaises(FileNotFoundError):
            self.launch()
        self.original.write_bytes(b"wrong image")
        with self.assertRaises(RuntimeError):
            self.launch()
        other = self.original.rename(self.original.with_suffix(".other"))
        self.original.symlink_to(other)
        with patch("hashlib.sha256") as digest:
            with self.assertRaises(RuntimeError):
                self.launch()
            digest.assert_not_called()
        self.run.assert_not_called()

    def test_single_read_only_bind(self):
        self.original.write_bytes(b"fixture")
        with patch("hashlib.sha256") as digest:
            digest.return_value.hexdigest.return_value = (
                "78a4b240ff23b049f3bb5ba0ccf40fdcac83758cabc1eb9d2ec7b6e705503ce9"
            )
            self.launch()
            digest.assert_called_once_with(b"fixture")
        self.run.assert_called_once()
        command = self.run.call_args.args[1]
        self.assertEqual(command[:6], ["lxc-start", "-P", "/test/lxc", "-F", "-n", "waydroid"])
        self.assertEqual(command[6], "-s")
        self.assertRegex(command[7], r"^lxc\.hook\.pre-mount=/nix/store/[^/]+-waydroid-pid-limit$")
        self.assertEqual(command[8:], [
            "-s", "lxc.mount.auto=cgroup:rw",
            "-s", f"lxc.mount.entry={compositor} system/bin/surfaceflinger none bind,ro 0 0",
            "--", "/init",
        ])
        self.assertEqual(self.original.read_bytes(), b"fixture")


if __name__ == "__main__":
    main(argv=[sys.argv[0]])

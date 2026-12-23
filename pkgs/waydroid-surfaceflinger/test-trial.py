"""Exercise the packaged LXC launch with a simulated mounted system image."""

import ast
from contextlib import suppress
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import TestCase, main
from unittest.mock import Mock, patch


helper, compositor, framework = sys.argv[1:]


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
        self.jar = root / "system/framework/services.jar"
        self.jar.parent.mkdir(parents=True)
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

    def valid_images(self):
        digests = {
            b"compositor": "78a4b240ff23b049f3bb5ba0ccf40fdcac83758cabc1eb9d2ec7b6e705503ce9",
            b"framework": "2634ae4c9f2d8fcb9e3cf269606bd8f0e99ae8b53dd04beaa409dde7842a72cb",
        }
        return patch("hashlib.sha256", side_effect=lambda b:
                     SimpleNamespace(hexdigest=lambda: digests.get(b, "")))

    def test_reject_unqualified_framework(self):
        self.original.write_bytes(b"compositor")
        with self.valid_images():
            with self.assertRaises(FileNotFoundError):
                self.launch()
            self.jar.write_bytes(b"wrong image")
            with self.assertRaises(RuntimeError):
                self.launch()
            other = self.jar.rename(self.jar.with_suffix(".other"))
            other.write_bytes(b"framework")
            self.jar.symlink_to(other)
            with self.assertRaises(RuntimeError):
                self.launch()
        self.run.assert_not_called()

    def test_read_only_binds(self):
        self.original.write_bytes(b"compositor")
        self.jar.write_bytes(b"framework")
        with self.valid_images():
            self.launch()
        self.run.assert_called_once()
        command = self.run.call_args.args[1]
        self.assertEqual(command[:6], ["lxc-start", "-P", "/test/lxc", "-F", "-n", "waydroid"])
        self.assertEqual(command[6], "-s")
        self.assertRegex(command[7], r"^lxc\.hook\.pre-mount=/nix/store/[^/]+-waydroid-pid-limit$")
        self.assertEqual(command[8:], [
            "-s", "lxc.mount.auto=cgroup:rw",
            "-s", f"lxc.mount.entry={compositor} system/bin/surfaceflinger none bind,ro 0 0",
            "-s", f"lxc.mount.entry={framework} system/framework/services.jar none bind,ro 0 0",
            "--", "/init",
        ])
        self.assertEqual(self.original.read_bytes(), b"compositor")
        self.assertEqual(self.jar.read_bytes(), b"framework")


if __name__ == "__main__":
    main(argv=[sys.argv[0]])

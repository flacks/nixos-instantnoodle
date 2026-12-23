"""Exercise the packaged LXC launch with a simulated mounted system image."""

import ast
import hashlib
import json
from contextlib import suppress
from pathlib import Path
import sys
from tempfile import TemporaryDirectory
from types import SimpleNamespace
from unittest import TestCase, main
from unittest.mock import Mock


helper, compositor, framework = sys.argv[1:]


class DisplayMounts(TestCase):
    def setUp(self):
        source = ast.parse(Path(helper).read_text())
        start = next(
            node for node in source.body
            if isinstance(node, ast.FunctionDef) and node.name == "start"
        )
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.work = Path(tmp.name).resolve()
        root = self.work / "rootfs"
        self.original = root / "system/bin/surfaceflinger"
        self.original.parent.mkdir(parents=True)
        self.jar = root / "system/framework/services.jar"
        self.jar.parent.mkdir(parents=True)
        self.original.write_bytes(b"compositor")
        self.jar.write_bytes(b"framework")
        self.images = self.work / "images"
        self.images.mkdir()
        self.state = self.work / ".mobile-hwcomposer/state.json"
        self.state.parent.mkdir()
        self.cache = {}
        for name in ("system.img", "vendor.img"):
            image = self.images / name
            image.write_bytes(name.encode())
            info = image.stat()
            self.cache[name] = {
                "identity": [info.st_dev, info.st_ino, info.st_size, info.st_mtime_ns, info.st_ctime_ns],
                "observed": hashlib.sha256(image.read_bytes()).hexdigest(),
            }
        self.save()
        self.run = Mock()
        self.config = {"waydroid": {"images_path": str(self.images)}}
        ns = {
            "Path": Path,
            "suppress": suppress,
            "os": Mock(),
            "tools": SimpleNamespace(
                config=SimpleNamespace(
                    defaults={"lxc": "/test/lxc", "rootfs": str(root), "work": str(self.work)},
                    load=lambda args: self.config,
                ),
                helpers=SimpleNamespace(run=SimpleNamespace(user=self.run)),
            ),
            "wait_for_running": Mock(),
            "refresh_camera_nodes": Mock(),
            "refresh_gnss_nodes": Mock(),
        }
        # Use tiny local files in place of the Android images. Require the
        # actual launcher to contain the exact approved hashes first.
        mounts = next(n for n in source.body if isinstance(n, ast.FunctionDef)
                      and n.name == "display_mounts")
        replacements = {
            "ba4da2882999bc09a63eab5f2b02a77cdce13df0b72b98fea58a4d7ccb125f4d": b"system.img",
            "6dbf79ef655804c3f5d6eebbcac13108fe3bb8c2448bae4c04528a63920ff533": b"vendor.img",
            "78a4b240ff23b049f3bb5ba0ccf40fdcac83758cabc1eb9d2ec7b6e705503ce9": b"compositor",
            "2634ae4c9f2d8fcb9e3cf269606bd8f0e99ae8b53dd04beaa409dde7842a72cb": b"framework",
        }
        for node in ast.walk(mounts):
            if isinstance(node, ast.Constant) and node.value in replacements:
                node.value = hashlib.sha256(replacements.pop(node.value)).hexdigest()
        self.assertFalse(replacements)
        exec(compile(ast.Module(body=[mounts, start], type_ignores=[]), helper, "exec"), ns)
        self.launch = lambda: ns["start"](SimpleNamespace(log="/test/log"))

    def save(self):
        self.state.write_text(json.dumps({"images": self.cache}))

    def stock(self):
        self.run.reset_mock()
        self.launch()
        self.run.assert_called_once()
        self.assertEqual(self.run.call_args.args[1][8:],
                         ["-s", "lxc.mount.auto=cgroup:rw", "--", "/init"])

    def test_unknown_or_stale_images(self):
        for name in self.cache:
            with self.subTest(name=name):
                entry = self.cache[name]
                previous = entry["observed"]
                entry["observed"] = "unqualified"
                self.save()
                self.stock()
                entry["observed"] = previous
                entry["identity"][1] += 1
                self.save()
                self.stock()
                entry["identity"][1] -= 1
        self.save()
        self.config["waydroid"]["images_path"] = "/other/images"
        self.stock()

    def test_unavailable_qualification(self):
        for content in ("{}", "null", "bad json", '{"images": []}'):
            self.state.write_text(content)
            self.stock()
        self.state.unlink()
        self.stock()

    def test_never_bind_a_partial_pair(self):
        for path in (self.original, self.jar):
            with self.subTest(path=path):
                other = path.rename(path.with_suffix(".other"))
                self.stock()
                path.write_bytes(b"different")
                self.stock()
                path.unlink()
                path.symlink_to(other)
                self.stock()
                path.unlink()
                other.rename(path)

    def test_read_only_binds(self):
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

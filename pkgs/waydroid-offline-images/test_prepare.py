"""Use small synthetic images. Supply the phone Waydroid output for initializer replay."""

import ast
import configparser
import hashlib
import logging
import os
import stat
import sys
import unittest
from pathlib import Path
from tempfile import TemporaryDirectory
from types import SimpleNamespace as NS
from unittest.mock import Mock, patch

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import first_init
import prepare


class Images(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.parent = Path(tmp.name).resolve()
        self.source = self.parent / "source"
        self.source.mkdir()
        self.work = self.parent / "work"
        self.images = self.work / "images"
        self.vendor = self.source / "vendor.img"
        self.manifest = self.source / "SHA256SUMS"
        pins = {}
        for name in prepare.IMAGES:
            data = name.encode()
            (self.source / name).write_bytes(data)
            pins[name] = len(data), hashlib.sha256(data).hexdigest()
        self.enterContext(patch.object(prepare, "IMAGES", pins))


class Staging(Images):
    def reject(self):
        with self.assertRaises((ValueError, OSError)):
            prepare.prepare(self.source, self.work)
        self.assertFalse(self.work.exists())

    def test_clean_stage(self):
        self.manifest.write_text(
            "".join(f"{digest}  {name}\n" for name, (_, digest) in prepare.IMAGES.items())
        )
        prepare.prepare(self.source)
        self.assertFalse(self.work.exists())
        prepare.prepare(self.source, self.work)
        self.assertEqual(set(os.listdir(self.work)), {"images"})
        self.assertEqual(set(os.listdir(self.images)), set(prepare.IMAGES))
        for path in (self.work, self.images):
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o700)
        for path in self.images.iterdir():
            self.assertEqual(path.read_bytes(), path.name.encode())
            self.assertEqual(stat.S_IMODE(path.stat().st_mode), 0o400)
            self.assertFalse(path.samefile(self.source / path.name))

    def test_manifest_mismatch(self):
        self.manifest.write_bytes(b"x" * 154)
        self.reject()

    def test_no_extra_content(self):
        for name in ("data", "waydroid.cfg", "user.img", ".mobile-hwcomposer"):
            (self.source / name).mkdir()
            self.reject()
            (self.source / name).rmdir()

    def test_missing_truncated_and_corrupt(self):
        for path in list(self.source.iterdir()):
            original = path.read_bytes()
            path.unlink()
            self.reject()
            path.write_bytes(original[:-1])
            self.reject()
            path.write_bytes(original[::-1])
            self.reject()
            path.write_bytes(original)

    def test_file_types(self):
        old = self.parent / "old"
        self.vendor.rename(old)
        self.vendor.symlink_to(old)
        self.reject()
        self.vendor.unlink()
        os.mkfifo(self.vendor)
        self.reject()
        self.vendor.unlink()
        self.vendor.hardlink_to(old)
        self.reject()

    def test_existing_work(self):
        self.work.mkdir()
        for name in (None, "data", "overlay_rw", "waydroid.cfg"):
            if name:
                (self.work / name).write_bytes(b"keep")
            with self.assertRaises(ValueError):
                prepare.prepare(self.source, self.work)
            self.assertFalse(self.images.exists())
            if name:
                self.assertEqual((self.work / name).read_bytes(), b"keep")

    def test_destination_and_source_boundaries(self):
        with self.assertRaises(ValueError):
            prepare.prepare(self.source, self.source / "new")
        self.assertFalse((self.source / "new").exists())
        self.work.symlink_to("missing")
        self.reject()
        self.work.unlink()
        alias = self.parent / "alias"
        alias.symlink_to(self.source)
        with self.assertRaises(ValueError):
            prepare.prepare(alias, self.work)
        self.parent.chmod(0o755)
        self.reject()
        with self.assertRaises(ValueError):
            prepare.prepare(Path("/var/lib/waydroid/images"))

    def test_incomplete_or_corrupt_copy_is_never_published(self):
        with patch.object(prepare.shutil, "copyfileobj", side_effect=OSError):
            self.reject()
        with patch.object(
            prepare.shutil, "copyfileobj", lambda src, dst, size: dst.write(src.read()[::-1])
        ):
            self.reject()
        self.assertEqual(os.listdir(self.parent), ["source"])

    def test_source_changed_during_copy(self):
        copy = prepare.shutil.copyfileobj

        def change_after_copy(src, dst, size):
            copy(src, dst, size)
            self.vendor.chmod(0o600)

        with patch.object(prepare.shutil, "copyfileobj", change_after_copy):
            self.reject()


def functions(path, names, ns):
    tree = ast.parse(path.read_text())
    tree.body = [n for n in tree.body if isinstance(n, ast.FunctionDef) and n.name in names]
    if {n.name for n in tree.body} != set(names):
        raise ValueError("incompatible Waydroid helpers")
    exec(compile(tree, str(path), "exec"), ns)  # noqa: S102 - trusted phone package
    return NS(**{name: ns[name] for name in names})


def replay(package, work):
    # Run the actual 1.6.3 initializer, config I/O and property generator on
    # the build host. Do not import ARM bindings or open device interfaces.
    root = package / "lib/waydroid/tools"
    helpers = NS(
        drivers=NS(setupBinderNodes=Mock(), probeAshmemDriver=Mock()),
        arch=NS(host=lambda: "arm64"),
        props=NS(host_get=lambda args, key: ""),
        gpu=NS(getDriNode=lambda args: (None, None)),
        images=NS(),
        logging=NS(init=Mock()),
    )
    tools = NS(config=NS(), helpers=helpers)
    config = (root / "config/__init__.py").read_text()
    ns = {
        "tools": tools,
        "helpers": helpers,
        "os": os,
        "logging": logging,
        "stat": stat,
        "configparser": configparser,
    }
    # Load the actual defaults before substituting the scratch work path.
    exec(  # noqa: S102 - trusted phone package
        config[config.index("version =") : config.index("session_defaults =")],
        {**ns, "__file__": __file__},
        vars(tools.config),
    )
    for key, value in tools.config.defaults.items():
        if isinstance(value, str):
            tools.config.defaults[key] = value.replace("/var/lib/waydroid", str(work))
    tools.config.load = functions(root / "config/load.py", ["load"], ns).load
    tools.config.save = functions(root / "config/save.py", ["save"], ns).save
    tools.prep_args = functions(
        root / "__init__.py", ["prep_args"], dict(ns, config=tools.config)
    ).prep_args
    tools.actions = NS(
        initializer=functions(
            root / "actions/initializer.py",
            ["setup_config", "init", "get_vendor_type", "is_initialized"],
            ns,
        )
    )

    def binder(args):
        args.BINDER_DRIVER, args.VNDBINDER_DRIVER, args.HWBINDER_DRIVER = (
            "binder",
            "vndbinder",
            "hwbinder",
        )

    def lxc(args):
        target = work / "lxc/waydroid/config"
        target.parent.mkdir(parents=True)
        data = root.parent / "data/configs"
        template = "".join((data / f"config_{part}").read_text() for part in ("base", "3", "4"))
        target.write_text(
            template.replace("LXCARCH", "aarch64").replace("/var/lib/waydroid", str(work))
        )
        (target.parent / "waydroid.seccomp").write_bytes((data / "waydroid.seccomp").read_bytes())
        (target.parent / "config_session").touch()
        nodes = [
            f"lxc.mount.entry = /dev/{name} dev/{name} none bind,create=file,optional 0 0"
            for name in ("binder", "vndbinder", "hwbinder")
        ]
        (target.parent / "config_nodes").write_text("\n".join(nodes))

    helpers.drivers.setupBinderNodes.side_effect = binder
    # Prevent reads from host /dev and /proc in the property generator.
    pure = NS(path=NS(isfile=lambda p: False, exists=lambda p: False))
    helpers.lxc = functions(root / "helpers/lxc.py", ["make_base_props"], dict(ns, os=pure))
    helpers.lxc.setup_host_perms = Mock()
    helpers.lxc.set_lxc_config = lxc
    return tools


class Pins(unittest.TestCase):
    def test_display_guard(self):
        source = (HERE.parent / "waydroid-surfaceflinger/display.patch").read_text()
        for name, (_, digest) in prepare.IMAGES.items():
            self.assertIn(f'("{name}", "{digest}")', source)
            if package:
                lxc = package / "lib/waydroid/tools/helpers/lxc.py"
                self.assertIn(f'("{name}", "{digest}")', lxc.read_text())


class FirstInit(Images):
    def setUp(self):
        if not package:
            self.skipTest("pass the phone Waydroid package path for initializer replay")
        super().setUp()
        prepare.prepare(self.source, self.work)
        self.enterContext(patch.object(first_init, "WORK", self.work))
        self.enterContext(patch.object(first_init.shutil, "which", return_value="/test/command"))
        self.tools = replay(package, self.work)
        self.config = self.work / "waydroid.cfg"
        self.scratch = self.work / ".offline-init"

    def test_offline_and_single_use(self):
        first_init.first_init(self.tools)
        cfg = configparser.ConfigParser()
        cfg.read(self.work / "waydroid.cfg")
        self.assertEqual(cfg["waydroid"]["images_path"], str(self.images))
        self.assertEqual(cfg["waydroid"]["arch"], "arm64")
        self.assertEqual(cfg["waydroid"]["vendor_type"], "MAINLINE")
        self.assertEqual(cfg["waydroid"]["system_ota"], "None")
        self.assertEqual(cfg["waydroid"]["vendor_ota"], "None")
        self.assertIn(
            "waydroid.updater.disabled=true", (self.work / "waydroid_base.prop").read_text()
        )
        self.assertFalse((self.work / "data").exists())
        self.assertFalse((self.scratch / "pending.cfg").exists())
        self.assertEqual(stat.S_IMODE(self.work.stat().st_mode), 0o755)
        self.work.chmod(0o700)
        with self.assertRaises(ValueError):
            first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_called_once()

    def test_missing_commands_before_binder_or_config(self):
        for missing in first_init.COMMANDS:
            with self.subTest(command=missing):
                first_init.shutil.which.side_effect = lambda name, skip=missing: (
                    None if name == skip else name
                )
                with self.assertRaisesRegex(ValueError, "missing first-init commands"):
                    first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_not_called()
        self.assertEqual(os.listdir(self.work), ["images"])

    def test_reject_alternate_paths_before_binder(self):
        defaults = self.tools.config.defaults
        for key in (
            "work",
            "images_path",
            "rootfs",
            "overlay",
            "overlay_rw",
            "overlay_work",
            "lxc",
            "host_perms",
        ):
            with (
                self.subTest(key=key),
                patch.dict(defaults, {key: str(self.parent)}),
                self.assertRaises(ValueError),
            ):
                first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_not_called()
        self.assertEqual(os.listdir(self.work), ["images"])

    def test_late_lxc_error_retains_evidence_without_publishing(self):
        def fail_late(args):
            self.assertTrue((self.work / "rootfs").is_dir())
            self.assertTrue((self.scratch / "pending.cfg").is_file())
            self.assertFalse(self.config.exists())
            raise OSError("late LXC failure")

        self.tools.helpers.lxc.set_lxc_config = fail_late
        with self.assertRaisesRegex(OSError, "late LXC failure"):
            first_init.first_init(self.tools)
        self.assertFalse(self.config.exists())
        self.assertTrue((self.scratch / "pending.cfg").is_file())
        self.assertIn("late LXC failure", (self.scratch / "waydroid.log").read_text())
        self.assertEqual(stat.S_IMODE(self.work.stat().st_mode), 0o700)
        with self.assertRaises(ValueError):
            first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_called_once()

    def test_incomplete_lxc_never_publishes(self):
        original = self.tools.helpers.lxc.set_lxc_config

        def incomplete(args):
            original(args)
            (self.work / "lxc/waydroid/config").write_bytes(b"")

        self.tools.helpers.lxc.set_lxc_config = incomplete
        with self.assertRaisesRegex(RuntimeError, "incomplete LXC"):
            first_init.first_init(self.tools)
        self.assertFalse(self.config.exists())
        self.assertTrue((self.scratch / "pending.cfg").is_file())

    def test_unexpected_config_at_publication_survives(self):
        original = self.tools.helpers.lxc.make_base_props

        def raced(args):
            original(args)
            self.config.write_text("keep")

        self.tools.helpers.lxc.make_base_props = raced
        with self.assertRaises(FileExistsError):
            first_init.first_init(self.tools)
        self.assertEqual(self.config.read_text(), "keep")
        self.assertEqual(stat.S_IMODE(self.work.stat().st_mode), 0o700)
        self.assertTrue((self.scratch / "pending.cfg").is_file())

    def test_reject_extra_state_or_changed_images_before_binder(self):
        for path in (self.work / "overlay_rw", self.work / "rootfs", self.images / "userdata.img"):
            path.mkdir()
            with self.assertRaises(ValueError):
                first_init.first_init(self.tools)
            path.rmdir()
        (self.images / "vendor.img").unlink()
        with self.assertRaises(ValueError):
            first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_not_called()

    def test_reject_wrong_runtime(self):
        self.tools.config.version = "1.6.4"
        with self.assertRaises(ValueError):
            first_init.first_init(self.tools)
        self.tools.config.version = "1.6.3"
        self.tools.helpers.arch.host = lambda: "arm64_only"
        with self.assertRaises(ValueError):
            first_init.first_init(self.tools)
        self.tools.helpers.drivers.setupBinderNodes.assert_not_called()


package = None
if __name__ == "__main__":
    if len(sys.argv) > 1 and not sys.argv[1].startswith("-"):
        package = Path(sys.argv.pop(1))
    unittest.main()

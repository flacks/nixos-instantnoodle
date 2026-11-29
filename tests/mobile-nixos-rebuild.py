"""Refusal gates and activation boundaries for the native rebuild launcher."""

import contextlib
import io
import json
import tempfile
import types
import unittest
from pathlib import Path
from unittest.mock import patch


source = Path(__file__).parents[1] / "scripts/mobile-nixos-rebuild"
module = types.ModuleType("mobile_rebuild")
exec(compile(source.read_text(), str(source), "exec"), module.__dict__)


class RebuildBoundaryTests(unittest.TestCase):
    def setUp(self):
        self.scratch = tempfile.TemporaryDirectory(dir="/dev/shm")
        self.addCleanup(self.scratch.cleanup)
        self.root = Path(self.scratch.name)
        self.dirty = ""
        self.branch = "master"
        self.revision = "a" * 40
        self.published = self.revision
        self.flags = "CC=/nix/store/" + "a" * 32 + "-ccache-links-wrapper/bin/cc"
        self.calls = []

    def capture(self, *command):
        self.calls.append(command)
        if command[0] == "git":
            return {
                "--show-toplevel": str(self.root),
                "--porcelain": self.dirty,
                "--show-current": self.branch,
                "HEAD": self.revision,
                "@{upstream}": self.published,
            }[command[-1]]
        if command[1] == "eval":
            return json.dumps(
                {
                    "kernelDrv": "/nix/store/kernel.drv",
                    "system": "/nix/store/system",
                    "architecture": "aarch64-linux",
                    "installer": True,
                }
            )
        return json.dumps(
            {"derivations": {"kernel": {"env": {"makeFlags": self.flags}}}}
        )

    def invoke(self, *extra):
        with (
            patch.object(module, "capture", self.capture),
            contextlib.redirect_stdout(io.StringIO()),
        ):
            return module.main(["boot", "test-phone", "--flake", str(self.root), *extra])

    def test_unpublished_source_and_non_ccache_kernel_never_reach_rebuild(self):
        for field, bad in [
            ("dirty", " M file"),
            ("branch", "feature"),
            ("published", "b" * 40),
            ("flags", "CC=gcc"),
        ]:
            original = getattr(self, field)
            setattr(self, field, bad)
            with patch.object(module.subprocess, "call") as activation:
                with self.assertRaises(module.PreflightError):
                    self.invoke()
                activation.assert_not_called()
            setattr(self, field, original)

    def test_check_performs_no_build_or_activation(self):
        with patch.object(module.subprocess, "call") as activation:
            self.assertEqual(self.invoke("--check"), 0)
            activation.assert_not_called()

    def test_host_compiler_cache_does_not_satisfy_kernel_cache_gate(self):
        self.flags = "CC=/nix/store/gcc/bin/cc HOST" + self.flags
        with patch.object(module.subprocess, "call") as activation:
            with self.assertRaises(module.PreflightError):
                self.invoke()
            activation.assert_not_called()

    def test_rebuild_uses_evaluated_git_object_and_native_builders(self):
        with patch.object(module.subprocess, "call", return_value=0) as activation:
            self.assertEqual(self.invoke(), 0)
            command = activation.call_args.args[0]
        self.assertEqual(command[:2], ["nixos-rebuild", "boot"])
        source = command[command.index("--flake") + 1]
        self.assertIn("?rev=" + self.revision, source)
        evaluated = next(call for call in self.calls if call[0:2] == ("nix", "eval"))
        self.assertIn(
            source.replace("#test-phone", "#nixosConfigurations.test-phone.config"), evaluated
        )
        self.assertEqual(command[command.index("--max-jobs") + 1], "0")
        self.assertEqual(command[command.index("--builders") + 1], "@/etc/nix/machines")
        self.assertEqual(command[-3:], ["--option", "extra-platforms", "i686-linux"])
        self.assertNotIn("reboot", command)

    def test_failure_is_returned_without_retry_or_reboot(self):
        with (
            patch.object(module, "capture", self.capture),
            patch.object(module.subprocess, "call", return_value=17) as activation,
            contextlib.redirect_stdout(io.StringIO()),
        ):
            self.assertEqual(
                module.main(["switch", "test-phone", "--flake", str(self.root)]), 17
            )
            activation.assert_called_once()


if __name__ == "__main__":
    unittest.main()

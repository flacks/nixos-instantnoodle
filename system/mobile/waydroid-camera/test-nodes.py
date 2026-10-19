"""Run the real patched Waydroid migration in an isolated filesystem."""
import ast
import os
from pathlib import Path
import re
import sys
import tempfile
from types import SimpleNamespace
import unittest

source = ast.parse(Path(sys.argv.pop(1)).read_text())
functions = {node.name: node for node in source.body if isinstance(node, ast.FunctionDef)}


class NodeTests(unittest.TestCase):
    def test_initialized_installation_migrates_camera_mounts_only(self):
        self.assertTrue('refresh_camera_nodes' in functions, 'Startup migration is missing')
        with tempfile.TemporaryDirectory() as directory:
            root = Path(directory)
            (root/'waydroid').mkdir()
            path = root/'waydroid/config_nodes'
            keep = 'lxc.mount.entry = /custom/dev custom/dev none bind,create=file 0 0\n'
            path.write_text(keep + 'lxc.mount.entry = /dev/video0 dev/video0 none bind 0 0\n'
                            + 'lxc.mount.entry = /dev/video42 dev/video42 none bind 0 0\n')
            session = root/'waydroid/config_session'
            session.write_text('preserve session')
            module = ast.Module(body=[functions['refresh_camera_nodes']], type_ignores=[])
            values = {'Path':Path, 'os':os, 're':re, 'tempfile':tempfile,
                      'tools':SimpleNamespace(config=SimpleNamespace(defaults={'lxc':directory}))}
            exec(compile(ast.fix_missing_locations(module),'migration-test','exec'),values)
            values['refresh_camera_nodes'](None)
            result = path.read_text()
            self.assertIn(keep, result)
            self.assertNotIn('= /dev/video', result)
            self.assertEqual(result.count('/dev/waydroid-camera/video42'), 1)
            self.assertEqual(result.count('/dev/waydroid-camera/video43'), 1)
            self.assertEqual(result.count('/run/waydroid-camera-control'), 1)
            self.assertNotIn(' dev/socket/', result)  # Android first-stage init creates /dev/socket.
            self.assertIn(' dev/mobile-camera none bind,create=dir', result)
            self.assertEqual(session.read_text(), 'preserve session')
            values['refresh_camera_nodes'](None)
            self.assertEqual(path.read_text(), result)

    def test_every_lxc_start_runs_the_migration_first(self):
        first = functions['start'].body[0]
        self.assertIsInstance(first, ast.Expr)
        self.assertIsInstance(first.value, ast.Call)
        self.assertIsInstance(first.value.func, ast.Name)
        self.assertEqual(first.value.func.id, 'refresh_camera_nodes')


if __name__ == '__main__': unittest.main()

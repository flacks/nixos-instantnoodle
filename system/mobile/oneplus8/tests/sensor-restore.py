"""Offline sensor restore checks using only synthetic inputs."""
import hashlib
import importlib.util
import io
import json
import os
from pathlib import Path
import sys
import tarfile
import tempfile
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location(
    'sensor_state', Path(__file__).resolve().parents[1] / 'sensor-state.py')
state = importlib.util.module_from_spec(spec)
spec.loader.exec_module(state)


def archive(path, files):
    with tarfile.open(path, 'w:gz') as tar:
        for name, data in files.items():
            member = tarfile.TarInfo(name)
            member.size = len(data)
            tar.addfile(member, io.BytesIO(data))


class Restore(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.base = Path(tmp.name)
        self.dest = self.base / 'state'
        self.registry = self.base / 'registry.tgz'
        self.config = self.base / 'config.tgz'
        self.receipt = self.base / 'manifest.json'
        self.inputs = {'registry/prox': b'near', 'registry/empty': b''}
        self.settings = {'vendor-sensors/sns_reg_config': b'stock',
                         'vendor-sensors/config/unused': b'extra',
                         'sns_reg_version': b'1', 'cali_coe': b'coeff'}
        archive(self.registry, self.inputs)
        archive(self.config, self.settings)
        files = {'registry/prox': b'near', 'registry/empty': b'',
                 'sns_reg.conf': b'stock', 'sns_reg_version': b'1', 'cali_coe': b'coeff'}
        self.manifest = {'format': 1, 'owner': 'unit-a',
                         'files': {'sensors/' + k: hashlib.sha256(v).hexdigest()
                                   for k, v in files.items()}}
        self.receipt.write_text(json.dumps(self.manifest))
        self.args = ['provision', str(self.registry), str(self.config),
                     '--directory', str(self.dest)]
        self.restore = ['--restore-manifest', str(self.receipt)]

    def check(self, *args):
        with patch.object(sys, 'argv', self.args + list(args)):
            state.main()

    def test_offline_checks_no_destination_or_device(self):
        with patch.object(state.os, 'geteuid', return_value=1000):
            self.check(*self.restore, '--check-for', 'unit-a')
        self.assertFalse(self.dest.exists())

    def test_requires_receipt_offline(self):
        with patch.object(sys, 'stderr', io.StringIO()), self.assertRaises(SystemExit):
            self.check('--check-for', 'unit-a')
        self.assertFalse(self.dest.exists())

    def test_wrong_owner_version_or_file_map(self):
        for bad in [dict(self.manifest, owner='unit-b'), dict(self.manifest, format=True),
                    dict(self.manifest, files={}), dict(self.manifest, extra=1)]:
            self.receipt.write_text(json.dumps(bad))
            with self.assertRaisesRegex(ValueError, 'manifest'):
                self.check(*self.restore, '--check-for', 'unit-a')
        self.assertFalse(self.dest.exists())

    def test_duplicate_receipt_field(self):
        self.receipt.write_text('{"owner":"unit-b",' + json.dumps(self.manifest)[1:])
        with self.assertRaisesRegex(ValueError, 'manifest'):
            self.check(*self.restore, '--check-for', 'unit-a')

    def test_mixed_and_changed_archives(self):
        for inputs in [{'registry/prox': b'near'}, dict(self.inputs, **{'registry/extra': b''}),
                       dict(self.inputs, **{'registry/prox': b'far'})]:
            archive(self.registry, inputs)
            with self.assertRaisesRegex(ValueError, 'manifest'):
                self.check(*self.restore, '--check-for', 'unit-a')
        archive(self.registry, self.inputs)
        archive(self.config, dict(self.settings, cali_coe=b'foreign'))
        with self.assertRaisesRegex(ValueError, 'manifest'):
            self.check(*self.restore, '--check-for', 'unit-a')

    def test_restore_to_empty_target_and_refuse_repeat(self):
        before = os.umask(0o077)
        self.addCleanup(os.umask, before)
        with (patch.object(state.os, 'geteuid', return_value=0),
              patch.object(state.socket, 'gethostname', return_value='unit-a'),
              patch.object(Path, 'read_bytes', return_value=b'oneplus,instantnoodle\0')):
            self.check(*self.restore)
            with (patch.object(sys, 'stderr', io.StringIO()),
                  patch.object(state, 'private_directory') as checked,
                  self.assertRaises(SystemExit)):
                self.check(*self.restore)
            checked.assert_called_once_with(self.dest)
        self.assertEqual(json.loads((self.dest / 'manifest.json').read_bytes()), self.manifest)
        root = self.dest / 'root'
        self.assertEqual({str(p.relative_to(root)): hashlib.sha256(p.read_bytes()).hexdigest()
                          for p in root.rglob('*') if p.is_file()}, self.manifest['files'])
        self.assertFalse((self.base / 'state.provisioning').exists())

    def test_require_regular_receipt(self):
        saved = self.receipt.rename(self.base / 'copy.json')
        self.receipt.symlink_to(saved)
        with self.assertRaisesRegex(ValueError, 'regular file'):
            self.check(*self.restore, '--check-for', 'unit-a')

    def test_restore_rejects_wrong_phone_before_staging(self):
        with (patch.object(state.os, 'geteuid', return_value=0),
              patch.object(state.socket, 'gethostname', return_value='unit-b'),
              patch.object(Path, 'read_bytes', return_value=b'oneplus,instantnoodle\0'),
              patch.object(Path, 'mkdir', side_effect=AssertionError('premature write')),
              self.assertRaisesRegex(ValueError, 'manifest')):
            self.check(*self.restore)
        self.assertFalse(self.dest.exists())


if __name__ == '__main__':
    unittest.main()

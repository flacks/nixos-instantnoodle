"""Host tests for bounded capture and honest stage-2 health reporting."""
import importlib.util
from pathlib import Path
import sys
import time
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location('physical_proof', Path(__file__).with_name('physical-proof.py'))
proof = importlib.util.module_from_spec(spec)
spec.loader.exec_module(proof)


class PhysicalProofTest(unittest.TestCase):
    def test_stalled_command_is_bounded(self):
        start = time.monotonic()
        result = proof.bounded_command([sys.executable, '-c', 'import time; time.sleep(60)'], timeout=0.1)
        self.assertLess(time.monotonic() - start, 2)
        self.assertFalse(result['complete'])
        self.assertNotEqual(result['returncode'], 0)

    def test_excessive_output_is_bounded(self):
        result = proof.bounded_command([sys.executable, '-c',
            'import os\nwhile True: os.write(1, b"x" * 4096)'], limit=1024)
        self.assertEqual(len(result['output']), 1024)
        self.assertFalse(result['complete'])

    def test_complete_command_preserves_exit_status(self):
        result = proof.bounded_command([sys.executable, '-c', 'print("failure"); raise SystemExit(7)'])
        self.assertEqual(result, dict(output='failure\n', returncode=7, complete=True))

    def health(self, failed='', state='running', complete=True):
        calls = []

        def capture(args, **kwargs):
            calls.append(args)
            output = failed if 'list-units' in args else state + '\n' if 'is-system-running' in args else 'captured\n'
            return dict(output=output, returncode=0 if state == 'running' or 'is-system-running' not in args else 1,
                        complete=complete)

        with patch.object(proof, 'bounded_command', side_effect=capture):
            return proof.collect_systemd('/systemctl', '/journalctl'), calls

    def test_healthy_boot_passes(self):
        result, _ = self.health()
        self.assertTrue(result['passed'])
        self.assertEqual(result['failed_units'], [])

    def test_failed_unit_retains_journal_and_fails_health(self):
        result, calls = self.health('broken.service loaded failed failed Example\n', 'degraded')
        self.assertFalse(result['passed'])
        self.assertEqual(result['failed_units'], ['broken.service'])
        self.assertEqual(result['journals']['broken.service']['output'], 'captured\n')
        self.assertTrue(any('--unit=broken.service' in call for call in calls))

    def test_incomplete_capture_cannot_pass(self):
        result, _ = self.health(complete=False)
        self.assertFalse(result['passed'])
        self.assertIn('failed-unit capture incomplete', result['error'])

    def test_starting_boot_cannot_pass(self):
        result, _ = self.health(state='starting')
        self.assertFalse(result['passed'])

    def test_missing_manager_returns_failure_receipt(self):
        result = proof.collect_systemd('/no-such-mobile-proof-systemctl', '/no-such-journalctl')
        self.assertFalse(result['passed'])
        self.assertIn('FileNotFoundError', result['error'])


if __name__ == '__main__':
    unittest.main()

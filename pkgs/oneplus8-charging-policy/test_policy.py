"""Exercise the real identity gate; only kernel attribute I/O is injected.

Author: Jean Lucas <jean@4ray.co>.
"""
import errno
import os
from pathlib import Path
import struct
import tempfile
import unittest

from policy import RequestError, Sysfs, apply_mode


NOTE = struct.pack('<III', 4, 20, 3) + b'GNU\0' + b'\xab' * 20


class KernelFixture:
    def __init__(self, root):
        self.root = root
        self.requests = []
        self.effective = 900000
        self.write_error = None
        self.after_write = None
        self.short_write = False
        self.node = root / 'firmware/devicetree/base/soc@0/spmi@c440000/pmic@2/charger@1000'
        self.adc = self.node.parent / 'adc@3100'
        self.device = root / 'devices/platform/charger'
        self.supply = self.device / 'power_supply/pm8150b-charger'
        self.driver = root / 'bus/platform/drivers/qcom-smbx-charger'
        self.module = root / 'module/qcom_smbx'
        for p in [self.node, self.adc, self.supply, self.driver, self.module]:
            p.mkdir(parents=True)
        self.put(root / 'firmware/devicetree/base/compatible', b'oneplus,instantnoodle\0qcom,sm8250\0')
        for n, v in [('input-current-limit-microamp', 900000),
                     ('qcom,active-charge-current-microamp', 1000000),
                     ('qcom,higher-input-current-microamp', 1800000),
                     ('qcom,higher-charge-current-microamp', 2000000)]:
            self.put(self.node / n, struct.pack('>I', v))
        self.put(self.node / 'io-channel-names', b'usbin_i\0usbin_v\0charging_skin\0')
        self.put(self.adc / 'phandle', struct.pack('>I', 42))
        self.put(self.node / 'io-channels', struct.pack('>6I', 42, 7, 42, 8, 42, 0x4d))
        self.put(self.module / 'notes/.note.gnu.build-id', NOTE)
        for n in ['watchdog_afp', 'hold_balance', 'sleep_monitor']:
            self.put(self.module / 'parameters' / n, b'Y\n')
        self.put(self.supply / 'input_current_limit', b'900000\n')
        self.put(self.supply / 'status', b'Charging\n')
        self.link(self.device / 'driver', self.driver)
        self.link(self.driver / 'module', self.module)
        self.link(self.device / 'of_node', self.node)
        self.link(self.supply / 'device', self.device)
        self.link(root / 'class/power_supply/pm8150b-charger', self.supply)

    @staticmethod
    def put(path, value):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(value)

    @staticmethod
    def link(path, target):
        path.parent.mkdir(parents=True, exist_ok=True)
        path.symlink_to(target, target_is_directory=True)

    def write(self, fd, data):
        # This is the kernel setter boundary: accept desired, expose effective.
        assert Path(os.readlink(f'/proc/self/fd/{fd}')) == self.supply / 'input_current_limit'
        self.requests.append(int(data))
        if self.write_error:
            raise self.write_error
        os.ftruncate(fd, 0)
        os.write(fd, f'{self.effective}\n'.encode())
        if self.after_write:
            self.after_write(self)
        return len(data) - 1 if self.short_write else len(data)


class PolicyTests(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root = Path(self.temp.name) / 'sys'
        self.kernel = KernelFixture(self.root)
        self.sysfs = Sysfs(self.root, writer=self.kernel.write)

    def apply(self, mode='higher', note=NOTE):
        return apply_mode(self.sysfs, note, mode)

    def denied_without_write(self):
        with self.assertRaises(RequestError):
            self.apply()
        self.assertEqual(self.kernel.requests, [])
        self.assertEqual((self.kernel.supply / 'status').read_bytes(), b'Charging\n')

    def test_thermal_limited_readback_keeps_one_retained_request(self):
        self.kernel.effective = 900000
        result = self.apply()
        self.assertEqual(self.kernel.requests, [1800000])
        self.assertEqual(result, {'state': 'requested', 'requested_ua': 1800000, 'effective_ua': 900000})

    def test_full_readback_reports_effective_without_another_write(self):
        self.kernel.effective = 1800000
        self.assertEqual(self.apply()['effective_ua'], 1800000)
        self.assertEqual(self.kernel.requests, [1800000])

    def test_standard_stop_requests_only_standard(self):
        self.assertEqual(self.apply('standard')['requested_ua'], 900000)
        self.assertEqual(self.kernel.requests, [900000])

    def test_explicit_three_amp_profile_requests_the_selected_ceiling(self):
        self.kernel.put(self.kernel.node / 'qcom,higher-input-current-microamp', struct.pack('>I', 3000000))
        selected = Sysfs(self.root, writer=self.kernel.write, higher_input_current=3000000)
        result = apply_mode(selected, NOTE, 'higher')
        self.assertEqual(self.kernel.requests, [3000000])
        self.assertEqual(result, {'state': 'requested', 'requested_ua': 3000000, 'effective_ua': 900000})
        self.assertEqual(apply_mode(selected, NOTE, 'standard')['requested_ua'], 900000)
        self.assertEqual(self.kernel.requests, [3000000, 900000])

    def test_three_amp_profile_requires_exact_hardware_ceiling(self):
        selected = Sysfs(self.root, writer=self.kernel.write, higher_input_current=3000000)
        with self.assertRaises(RequestError):
            apply_mode(selected, NOTE, 'higher')
        self.assertEqual(self.kernel.requests, [])

    def test_three_amp_failed_readback_compensates_to_standard(self):
        self.kernel.put(self.kernel.node / 'qcom,higher-input-current-microamp', struct.pack('>I', 3000000))
        selected = Sysfs(self.root, writer=self.kernel.write, higher_input_current=3000000)
        def invalid_once(kernel):
            kernel.after_write = None
            kernel.effective = 900000
            (kernel.supply / 'input_current_limit').write_bytes(b'3000001\n')
        self.kernel.after_write = invalid_once
        with self.assertRaises(RequestError) as error:
            apply_mode(selected, NOTE, 'higher')
        self.assertEqual(self.kernel.requests, [3000000, 900000])
        self.assertEqual(error.exception.result['compensation'], {'state': 'requested', 'effective_ua': 900000})

    def test_unsupported_input_profile_is_rejected_before_any_write(self):
        with self.assertRaises(ValueError):
            Sysfs(self.root, writer=self.kernel.write, higher_input_current=2500000)
        self.assertEqual(self.kernel.requests, [])

    def test_other_source_limits_are_not_treated_as_failures(self):
        for value in [0, 100000, 150000, 500000]:
            with self.subTest(value=value):
                self.kernel.effective = value
                self.assertEqual(self.apply()['effective_ua'], value)
        self.assertEqual(self.kernel.requests, [1800000] * 4)

    def test_wrong_loaded_module_never_reaches_setter(self):
        (self.kernel.module / 'notes/.note.gnu.build-id').write_bytes(NOTE[:-1] + b'\xcd')
        self.denied_without_write()

    def test_empty_expected_note_cannot_authorize(self):
        with self.assertRaises(RequestError):
            self.apply(note=b'')
        self.assertEqual(self.kernel.requests, [])

    def test_missing_identity_data_never_reaches_setter(self):
        paths = [self.kernel.module / 'notes/.note.gnu.build-id',
                 *[self.kernel.module / 'parameters' / n for n in ['watchdog_afp', 'hold_balance', 'sleep_monitor']],
                 self.kernel.node / 'qcom,higher-charge-current-microamp',
                 self.kernel.node / 'io-channels']
        for path in paths:
            with self.subTest(path=path.name):
                old = path.read_bytes(); path.unlink()
                self.denied_without_write()
                path.write_bytes(old)

    def test_disabled_protection_never_reaches_setter(self):
        for name in ['watchdog_afp', 'hold_balance', 'sleep_monitor']:
            with self.subTest(name=name):
                p = self.kernel.module / 'parameters' / name
                p.write_bytes(b'N\n'); self.denied_without_write(); p.write_bytes(b'Y\n')

    def test_wrong_compatible_never_reaches_setter(self):
        (self.root / 'firmware/devicetree/base/compatible').write_bytes(b'oneplus,other\0')
        self.denied_without_write()

    def test_wrong_driver_never_reaches_setter(self):
        p = self.kernel.device / 'driver'; p.unlink(); p.symlink_to(self.kernel.module)
        self.denied_without_write()

    def test_wrong_of_node_never_reaches_setter(self):
        p = self.kernel.device / 'of_node'; p.unlink(); p.symlink_to(self.kernel.adc)
        self.denied_without_write()

    def test_wrong_paired_current_property_never_reaches_setter(self):
        p = self.kernel.node / 'qcom,higher-input-current-microamp'
        p.write_bytes(struct.pack('>I', 3000000)); self.denied_without_write()

    def test_wrong_skin_provider_or_channel_never_reaches_setter(self):
        p = self.kernel.node / 'io-channels'
        for cells in [(42, 7, 42, 8, 99, 0x4d), (42, 7, 42, 8, 42, 0x4e)]:
            with self.subTest(cells=cells):
                p.write_bytes(struct.pack('>6I', *cells)); self.denied_without_write()

    def test_missing_charger_returns_absent_without_writing(self):
        (self.root / 'class/power_supply/pm8150b-charger').unlink()
        self.assertEqual(self.apply()['state'], 'absent')
        self.assertEqual(self.kernel.requests, [])

    def test_arbitrary_mode_never_reaches_setter(self):
        with self.assertRaises(RequestError):
            self.apply('3000000')
        self.assertEqual(self.kernel.requests, [])

    def test_busy_during_prepare_is_not_retried_or_compensated(self):
        self.kernel.write_error = OSError(errno.EBUSY, 'sleep preparing')
        with self.assertRaises(RequestError) as result:
            self.apply()
        self.assertEqual(self.kernel.requests, [1800000])
        self.assertEqual(result.exception.result['compensation']['state'], 'deferred')

    def test_late_setter_einval_cannot_be_assumed_to_preserve_old_intent(self):
        def fail_after_accept_once(k):
            if len(k.requests) == 1:
                raise OSError(errno.EINVAL, 'audit failed after retaining the request')
        self.kernel.after_write = fail_after_accept_once
        with self.assertRaises(RequestError) as result:
            self.apply()
        self.assertEqual(self.kernel.requests, [1800000, 900000])
        self.assertEqual(result.exception.result['compensation']['state'], 'requested')

    def test_failed_readback_requests_standard_once_and_retains_failure(self):
        count = [0]
        def corrupt_once(k):
            count[0] += 1
            if count[0] == 1:
                (k.supply / 'input_current_limit').write_bytes(b'unavailable\n')
        self.kernel.after_write = corrupt_once
        with self.assertRaises(RequestError) as result:
            self.apply()
        self.assertEqual(self.kernel.requests, [1800000, 900000])
        self.assertEqual(result.exception.result['state'], 'failed')
        self.assertEqual(result.exception.result['compensation']['state'], 'requested')

    def test_identity_loss_after_request_denies_compensation_write(self):
        self.kernel.after_write = lambda k: (k.module / 'notes/.note.gnu.build-id').unlink()
        with self.assertRaises(RequestError) as result:
            self.apply()
        self.assertEqual(self.kernel.requests, [1800000])
        self.assertEqual(result.exception.result['compensation']['state'], 'unavailable')

    def test_short_write_does_not_retry_remaining_bytes(self):
        self.kernel.short_write = True
        with self.assertRaises(RequestError) as result:
            self.apply()
        self.assertEqual(self.kernel.requests, [1800000, 900000])
        self.assertEqual(result.exception.result['compensation']['state'], 'failed')

    def test_input_attribute_symlink_cannot_redirect_the_write(self):
        path = self.kernel.supply / 'input_current_limit'
        path.unlink(); path.symlink_to(self.kernel.supply / 'status')
        self.denied_without_write()


if __name__ == '__main__':
    unittest.main()

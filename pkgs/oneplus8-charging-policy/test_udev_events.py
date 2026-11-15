"""Exercise the rendered charging rule with real udev and isolated fake sysfs.

Author: Jean Lucas <jean@4ray.co>.
"""
import json
import os
import subprocess
import unittest

import gi

gi.require_version('UMockdev', '1.0')
from gi.repository import UMockdev


class ChargerEvents(unittest.TestCase):
    def setUp(self):
        self.testbed = UMockdev.Testbed.new()

    def device(self, subsystem='power_supply', name='pm8150b-charger'):
        return self.testbed.add_device(
            subsystem, name, None, ['type', 'USB', 'online', '1'],
            ['POWER_SUPPLY_NAME', name],
        )

    def event(self, action, device):
        result = subprocess.run(
            [os.environ['UDEVADM'], 'test', '--json=short', '--action='+action,
             '--extra-rules-dir='+os.environ['RULES_DIR'], device],
            capture_output=True, text=True,
        )
        self.assertEqual(result.returncode, 0, result.stderr[-2000:])
        return dict(row.split('=', 1) for row in json.loads(result.stdout)['properties'])

    def owns_charger(self, properties):
        self.assertIn('systemd', properties.get('CURRENT_TAGS', '').split(':'))
        self.assertEqual(properties.get('SYSTEMD_ALIAS'), '/sys/class/power_supply/pm8150b-charger')
        self.assertIn('oneplus8-charging-policy.service', properties.get('SYSTEMD_WANTS', '').split())

    def test_registration_publishes_the_complete_service_binding(self):
        self.owns_charger(self.event('add', self.device()))

    def test_source_change_events_keep_the_complete_service_binding(self):
        device = self.device()
        self.owns_charger(self.event('add', device))
        for online in ['0', '1', '0', '1']:
            with self.subTest(online=online):
                self.testbed.set_attribute(device, 'online', online)
                self.owns_charger(self.event('change', device))

    def test_battery_and_other_power_supplies_cannot_request_this_service(self):
        for name in ['bq27411-0', 'pm8150b-charger-aux']:
            device = self.device(name=name)
            for action in ['add', 'change']:
                properties = self.event(action, device)
                self.assertNotIn('oneplus8-charging-policy.service', properties.get('SYSTEMD_WANTS', '').split())
                self.assertNotEqual(properties.get('SYSTEMD_ALIAS'), '/sys/class/power_supply/pm8150b-charger')

    def test_same_name_in_another_subsystem_cannot_request_this_service(self):
        device = self.device(subsystem='input')
        for action in ['add', 'change']:
            properties = self.event(action, device)
            self.assertNotIn('oneplus8-charging-policy.service', properties.get('SYSTEMD_WANTS', '').split())
            self.assertNotEqual(properties.get('SYSTEMD_ALIAS'), '/sys/class/power_supply/pm8150b-charger')


if __name__ == '__main__':
    unittest.main()

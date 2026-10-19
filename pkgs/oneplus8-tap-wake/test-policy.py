#!/usr/bin/env python3
import unittest

from policy import Policy


class WakePolicyTests(unittest.TestCase):
    def test_requires_selected_gesture_and_blank_screen(self):
        for mode in (0, 1, 2):
            for blank in (False, True):
                for gesture in (0, 1, 2, 14):
                    p = Policy(mode=mode, pocket=False, blank=blank)
                    self.assertEqual(p.tap(gesture, 1), blank and mode != 0 and gesture == mode)
                    self.assertEqual(p.driver_mode, 1 if blank and mode else 0)

    def test_double_tap_uses_two_firmware_single_taps(self):
        p = Policy(mode=2, blank=True, pocket=False)
        self.assertEqual(p.driver_mode, 1)
        self.assertFalse(p.tap(1, 1.0))
        self.assertTrue(p.tap(1, 1.2))
        self.assertFalse(p.tap(1, 1.3))

    def test_double_tap_rejects_slow_pairs_and_bounce(self):
        p = Policy(mode=2, blank=True, pocket=False)
        self.assertFalse(p.tap(1, 1.0))
        self.assertFalse(p.tap(1, 1.02))
        self.assertFalse(p.tap(1, 1.8))
        self.assertTrue(p.tap(1, 2.0))

    def test_pocket_transition_discards_first_tap(self):
        p = Policy(mode=2, blank=True)
        p.sensor(True, False, 0)
        self.assertFalse(p.tap(1, 1.0))
        p.sensor(True, True, 1.1)
        p.sensor(True, False, 1.2)
        self.assertFalse(p.tap(1, 1.5))
        self.assertTrue(p.tap(1, 1.7))

    def test_unknown_near_and_restarting_sensor_block_wake(self):
        p = Policy(mode=1, blank=True)
        self.assertFalse(p.tap(1, 0))
        p.sensor(True, True, 1)
        self.assertFalse(p.tap(1, 2))
        p.sensor(True, False, 3)
        self.assertFalse(p.tap(1, 3.1))
        self.assertTrue(p.tap(1, 3.3))
        p.sensor(False, None, 4)
        self.assertFalse(p.tap(1, 9))

    def test_near_far_bounce_restarts_debounce(self):
        p = Policy(mode=2, blank=True)
        p.sensor(True, False, 0)
        p.sensor(True, True, 0.2)
        p.sensor(True, False, 0.3)
        self.assertFalse(p.tap(2, 0.4))
        self.assertTrue(p.tap(2, 0.6))
        self.assertFalse(p.tap(2, 0.7))

    def test_sensor_claim_is_only_for_pocket_gated_screen_off(self):
        p = Policy(mode=1, blank=True)
        self.assertTrue(p.wants_sensor)
        p.blank = False
        self.assertFalse(p.wants_sensor)
        p.blank = True
        p.mode = 0
        self.assertFalse(p.wants_sensor)
        p.mode = 2
        p.pocket = False
        self.assertFalse(p.wants_sensor)
        self.assertTrue(p.tap(2, 1))


if __name__ == "__main__":
    unittest.main()

#!/usr/bin/env python3
"""Exercise real callback ordering with controlled D-Bus replies."""

import unittest
from types import SimpleNamespace
from unittest.mock import Mock, patch

from daemon import EVENT, READ_SENSOR, WakeService
from policy import Policy


class Value:
    def __init__(self, value):
        self.value = value

    def unpack(self):
        return self.value


class Callbacks(unittest.TestCase):
    def setUp(self):
        self.service = s = WakeService.__new__(WakeService)
        s.policy = Policy(mode=1, blank=True)
        s.claimed = False
        s.claim_failed = False
        s.sensor_pending = False
        s.sensor_retry = 0
        s.failed = False
        s.sleeping = False
        s.screen_epoch = 1
        s.set_mode = Mock()
        s.loop = Mock()
        s.sensor = Mock()
        s.sensor.get_name_owner.return_value = ":1.2"
        s.sensor.get_cached_property.side_effect = lambda name: Value(
            {"HasProximity": True, "ProximityNear": False}[name]
        )

    def start_claim(self):
        s = self.service
        cache = {"HasProximity": Value(False), "ProximityNear": Value(False)}
        s.sensor.get_cached_property.side_effect = cache.get
        s.sensor.set_cached_property.side_effect = cache.__setitem__
        s.reconcile()
        self.assertEqual(s.sensor.call.call_args.args[0], "ClaimProximity")
        s.sensor_done(s.sensor, None, ("ClaimProximity", ":1.2"))
        self.assertEqual(s.sensor.call.call_args.args[0], READ_SENSOR)
        self.assertFalse(s.policy.claimed)
        s.sensor_changed()
        self.assertEqual(s.sensor.call.call_count, 2)
        return s

    def test_late_sensor_discovery_without_property_signal(self):
        s = self.start_claim()
        s.sensor.call_finish.return_value = Value(({"HasProximity": True, "ProximityNear": False},))
        with patch("daemon.time.monotonic", return_value=10):
            s.sensor_done(s.sensor, None, (READ_SENSOR, ":1.2"))
        self.assertFalse(s.policy.tap(1, 10.2))
        self.assertTrue(s.policy.tap(1, 10.3))

    def test_covered_after_previous_far(self):
        s = self.start_claim()
        s.sensor.call_finish.return_value = Value(({"HasProximity": True, "ProximityNear": True},))
        s.sensor_done(s.sensor, None, (READ_SENSOR, ":1.2"))
        self.assertTrue(s.policy.near)
        self.assertFalse(s.policy.tap(1, float("inf")))

    def test_invalid_read_fails_closed_and_releases_before_retry(self):
        s = self.start_claim()
        s.sensor.call_finish.return_value = Value(({"HasProximity": True},))
        with patch("daemon.GLib.timeout_add_seconds", return_value=9) as timer:
            s.sensor_done(s.sensor, None, (READ_SENSOR, ":1.2"))
        timer.assert_called_once_with(5, s.retry_sensor)
        self.assertFalse(s.policy.claimed)
        self.assertFalse(s.policy.tap(1, float("inf")))
        s.retry_sensor()
        self.assertEqual(s.sensor.call.call_args.args[0], "ReleaseProximity")
        s.sensor_done(s.sensor, None, ("ReleaseProximity", ":1.2"))
        self.assertEqual(s.sensor.call.call_args.args[0], "ClaimProximity")

    def test_late_read_after_unblank_releases_and_does_not_arm(self):
        s = self.start_claim()
        s.policy.blank = False
        s.sensor.call_finish.return_value = Value(({"HasProximity": True, "ProximityNear": False},))
        s.sensor_done(s.sensor, None, (READ_SENSOR, ":1.2"))
        self.assertFalse(s.policy.claimed)
        self.assertEqual(s.sensor.call.call_args.args[0], "ReleaseProximity")

    def test_read_from_replaced_owner_is_ignored(self):
        s = self.start_claim()
        s.sensor.get_name_owner.return_value = ":1.3"
        s.sensor_owner_changed()
        s.sensor_done(s.sensor, None, (READ_SENSOR, ":1.2"))
        s.sensor.set_cached_property.assert_not_called()
        self.assertFalse(s.policy.claimed)
        self.assertEqual(s.sensor.call.call_args.args[-1], ("ClaimProximity", ":1.3"))

    def test_late_screen_reply_cannot_reblank_power_wake(self):
        s = self.service
        s.policy.blank = False
        bus = Mock()
        bus.call_finish.return_value = Value((True,))
        s.screen_read(bus, None, 0)
        self.assertFalse(s.policy.blank)
        s.set_mode.assert_not_called()

    def test_late_claim_after_power_wake_is_released(self):
        s = self.service
        s.policy.blank = False
        s.sensor_pending = True
        s.sensor_done(s.sensor, None, ("ClaimProximity", ":1.2"))
        self.assertEqual(s.sensor.call.call_args.args[0], "ReleaseProximity")
        self.assertFalse(s.policy.claimed)
        self.assertIsNone(s.policy.near)
        s.set_mode.assert_called_once_with(0)

    def test_claim_from_previous_service_owner_cannot_authorize_wake(self):
        s = self.service
        s.sensor_pending = True
        s.sensor_done(s.sensor, None, ("ClaimProximity", ":1.1"))
        self.assertFalse(s.policy.claimed)
        self.assertIsNone(s.policy.near)
        self.assertEqual(s.sensor.call.call_args.args[0], "ClaimProximity")

    def test_lost_sensor_owner_invalidates_far_value(self):
        s = self.service
        s.claimed = True
        s.policy.sensor(True, False, 0)
        s.sensor.get_name_owner.return_value = None
        s.sensor_owner_changed()
        self.assertFalse(s.policy.tap(1, 10))
        s.sensor.call.assert_not_called()

    def test_driver_failure_stops_instead_of_waking(self):
        s = self.service
        s.set_mode.side_effect = OSError("device absent")
        s.reconcile()
        self.assertTrue(s.failed)
        s.loop.quit.assert_called_once()
        s.sensor.call.assert_not_called()

    def test_sleep_defers_late_screen_and_sensor_reconciliation(self):
        s = self.service
        s.session = Mock()
        s.sleep_changed(None, None, None, None, None, Value((True,)))
        s.set_mode.assert_called_once_with(0)
        # Phosh/SensorProxy replies queued around PrepareForSleep must not
        # re-arm gesture I2C while the kernel powers down the controller.
        s.set_mode.side_effect = OSError("controller in system suspend")
        s.screen_changed(None, None, None, None, None, Value((True,)))
        s.sensor_changed()
        self.assertEqual(s.set_mode.call_count, 1)
        self.assertFalse(s.failed)
        s.loop.quit.assert_not_called()

    def test_duplicate_sleep_notification_does_not_touch_suspended_driver(self):
        s = self.service
        s.session = Mock()
        s.sleep_changed(None, None, None, None, None, Value((True,)))
        s.set_mode.side_effect = OSError("controller in system suspend")
        s.sleep_changed(None, None, None, None, None, Value((True,)))
        self.assertEqual(s.set_mode.call_count, 1)
        self.assertFalse(s.failed)

    def test_resume_waits_for_current_screen_state_before_rearming(self):
        s = self.service
        s.session = Mock()
        s.sleep_changed(None, None, None, None, None, Value((True,)))
        s.screen_changed(None, None, None, None, None, Value((True,)))
        self.assertEqual(s.set_mode.call_args.args, (0,))
        s.sleep_changed(None, None, None, None, None, Value((False,)))
        self.assertFalse(s.sleeping)
        self.assertFalse(s.policy.blank)
        self.assertEqual(s.session.call.call_args.args[3], "GetActive")
        bus = Mock()
        bus.call_finish.return_value = Value((True,))
        s.screen_read(bus, None, s.screen_epoch)
        self.assertEqual(s.set_mode.call_args.args, (1,))
        self.assertFalse(s.failed)

    def test_sleep_discards_queued_gesture_without_waking(self):
        s = self.service
        s.policy = Policy(mode=1, blank=True, pocket=False)
        s.sleeping = True
        s.fd = 0
        s.buffer = b""
        s.session = Mock()
        events = EVENT.pack(10, 0, 4, 2, 1)
        with patch("daemon.os.read", return_value=events):
            s.input_ready(0, 0)
        s.session.call.assert_not_called()
        s.set_mode.assert_not_called()

    def test_pocket_off_releases_claim(self):
        s = self.service
        s.claimed = True
        s.policy.pocket = False
        s.reconcile()
        self.assertEqual(s.sensor.call.call_args.args[0], "ReleaseProximity")

    def test_queued_pair_uses_event_timestamps(self):
        s = self.service
        s.policy = Policy(mode=2, blank=True, pocket=False)
        s.fd = 0
        s.buffer = b""
        s.session = Mock()
        events = EVENT.pack(10, 0, 4, 2, 1) + EVENT.pack(10, 200_000, 4, 2, 1)
        with patch("daemon.os.read", return_value=events):
            s.input_ready(0, 0)
        self.assertFalse(s.policy.blank)
        self.assertEqual(s.session.call.call_count, 1)
        self.assertEqual(s.session.call.call_args.args[3], "SetActive")

    def test_screen_cycle_cannot_join_separate_taps(self):
        s = self.service
        s.policy = Policy(mode=2, blank=True, pocket=False)
        self.assertFalse(s.policy.tap(1, 1.0))
        s.screen_changed(None, None, None, None, None, Value((False,)))
        s.screen_changed(None, None, None, None, None, Value((True,)))
        self.assertFalse(s.policy.tap(1, 1.2))
        self.assertTrue(s.policy.tap(1, 1.4))

    def test_settings_change_discards_first_tap(self):
        s = self.service
        s.policy = Policy(mode=2, blank=True, pocket=False)
        self.assertFalse(s.policy.tap(1, 1.0))
        s.settings = Mock()
        s.settings.get_uint.return_value = 2
        s.settings.get_boolean.return_value = False
        s.settings_changed()
        self.assertFalse(s.policy.tap(1, 1.2))

    def test_dropped_events_cannot_join_separate_taps(self):
        s = self.service
        s.policy = Policy(mode=2, blank=True, pocket=False)
        s.fd = 0
        s.buffer = b""
        s.session = Mock()
        events = (EVENT.pack(10, 0, 4, 2, 1) + EVENT.pack(10, 100_000, 0, 3, 0)
                  + EVENT.pack(10, 200_000, 4, 2, 1))
        with patch("daemon.os.read", return_value=events):
            s.input_ready(0, 0)
        s.session.call.assert_not_called()


if __name__ == "__main__":
    unittest.main()

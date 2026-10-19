"""Exercise route handoff at the paired PCM / phone hardware boundary."""

import importlib.util
import unittest
from pathlib import Path

path = Path(__file__).with_name("routing.py")
spec = importlib.util.spec_from_file_location("routing", path)
routing = importlib.util.module_from_spec(spec)
spec.loader.exec_module(routing)


class Backend:
    def __init__(self):
        self.events = []
        self.fail_stop = False

    def transmit(self, enabled):
        self.events.append(("tx", enabled))

    def start_headset(self, muted):
        self.events.append(("start", muted))

    def stop_headset(self):
        self.events.append(("stop",))
        if self.fail_stop:
            raise RuntimeError("Paired PCM has not closed")

    def phone(self, route, muted):
        self.events.append(("phone", route, muted))


class RoutingTests(unittest.TestCase):
    def test_accepted_mute_with_lost_reply_preserves_intent_on_fallback(self):
        backend = Backend()
        controller = routing.Controller(backend, "earpiece", muted=False)
        controller.select("bluetooth")

        def accepted_without_reply(enabled):
            backend.events.append(("tx", enabled))
            backend.transmit = Backend.transmit.__get__(backend)
            raise OSError("Reply lost after mute was applied")

        backend.transmit = accepted_without_reply
        with self.assertRaises(OSError):
            controller.set_muted(True)
        self.assertTrue(controller.muted)
        self.assertEqual(controller.route, "unavailable")
        controller.fallback()
        self.assertEqual(backend.events[-1], ("phone", "earpiece", True))

    def test_muted_call_stays_muted_across_both_route_changes(self):
        backend = Backend()
        controller = routing.Controller(backend, "earpiece", muted=True)
        controller.select("bluetooth")
        controller.select("speaker")
        self.assertEqual(backend.events[-1], ("phone", "speaker", True))
        self.assertIn(("start", True), backend.events)
        self.assertTrue(controller.muted)

    def test_mute_and_disconnect_return_to_the_last_phone_route(self):
        self.assertTrue(hasattr(routing.Controller, "set_muted"))
        self.assertTrue(hasattr(routing.Controller, "fallback"))
        backend = Backend()
        controller = routing.Controller(backend, "earpiece", muted=False)
        controller.select("speaker")
        controller.select("bluetooth")
        controller.set_muted(True)
        self.assertEqual(backend.events[-1], ("tx", False))
        self.assertTrue(controller.muted)
        controller.fallback()
        self.assertEqual(controller.route, "speaker")
        self.assertEqual(backend.events[-1], ("phone", "speaker", True))

    def test_headset_selection_keeps_pipewire_codec_preference_including_lc3(self):
        self.assertTrue(hasattr(routing, "headset_profile"))
        profiles = {
            "a2dp-sink": {
                "available": "yes",
                "sinks": 1,
                "sources": 0,
                "priority": 500,
            },
            # PipeWire gives its preferred codec the unsuffixed profile name.
            "headset-head-unit": {
                "available": "yes",
                "sinks": 1,
                "sources": 1,
                "priority": 4,
            },
            "headset-head-unit-msbc": {
                "available": "yes",
                "sinks": 1,
                "sources": 1,
                "priority": 3,
            },
            "headset-head-unit-cvsd": {
                "available": "yes",
                "sinks": 1,
                "sources": 1,
                "priority": 2,
            },
        }
        self.assertEqual(routing.headset_profile(profiles), "headset-head-unit")
        profiles["headset-head-unit"]["available"] = "no"
        self.assertEqual(routing.headset_profile(profiles), "headset-head-unit-msbc")
        profiles["headset-head-unit-msbc"]["sources"] = 0
        self.assertEqual(routing.headset_profile(profiles), "headset-head-unit-cvsd")
        profiles["headset-head-unit-cvsd"]["available"] = "no"
        with self.assertRaises(RuntimeError):
            routing.headset_profile(profiles)

    def test_failed_pair_close_never_enables_the_phone_microphone(self):
        backend = Backend()
        controller = routing.Controller(backend, "earpiece", muted=False)
        controller.select("bluetooth")
        backend.events.clear()
        backend.fail_stop = True
        with self.assertRaises(RuntimeError):
            controller.select("speaker")
        self.assertEqual(controller.route, "unavailable")
        self.assertEqual(backend.events, [("tx", False), ("stop",)])

    def test_bluetooth_to_speaker_closes_pcm_before_restoring_phone_audio(self):
        self.assertTrue(path.exists(), "An explicit call route controller is required")
        backend = Backend()
        controller = routing.Controller(backend, "earpiece", muted=False)
        controller.select("bluetooth")
        self.assertEqual(controller.route, "bluetooth")
        controller.select("speaker")
        self.assertEqual(controller.route, "speaker")
        self.assertEqual(
            backend.events,
            [
                ("tx", False),
                ("stop",),
                ("start", False),
                ("tx", False),
                ("stop",),
                ("phone", "speaker", False),
            ],
        )


if __name__ == "__main__":
    unittest.main()

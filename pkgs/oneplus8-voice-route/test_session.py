"""Call-bound ownership, ordered commands and unconditional paired cleanup."""

import importlib.util
import unittest
from pathlib import Path


class Backend:
    def __init__(self):
        self.events = []
        self.valid = True
        self.fail_cleanup = False

    def bind(self, call):
        self.events.append(("bind", call))

    def check(self):
        if not self.valid:
            raise RuntimeError("Call/runtime changed")

    def quiesce(self):
        self.events.append(("quiesce",))

    def prepare(self, source, sink):
        self.events.append(("prepare", source, sink))

    def mute(self, muted, headset):
        self.events.append(("mute", muted, headset))

    def restore(self):
        self.events.append(("restore",))

    def cleanup(self):
        self.events.append(("cleanup",))
        if self.fail_cleanup:
            raise RuntimeError("PCM not drained")


class SessionTests(unittest.TestCase):
    def setUp(self):
        path = Path(__file__).with_name("session.py")
        self.assertTrue(
            path.exists(), "A permanent executor must bind its own call lease"
        )
        spec = importlib.util.spec_from_file_location("session", path)
        module = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(module)
        self.module = module
        self.backend = Backend()
        self.session = module.Session(self.backend)
        self.serial = 0

    def request(self, operation, **fields):
        self.serial += 1
        return self.session.request(
            {"serial": self.serial, "operation": operation, **fields}
        )

    def bind(self):
        return self.request("bind", call="/org/freedesktop/ModemManager1/Call/3")

    def test_ordered_routes_share_one_bound_call_and_release(self):
        self.bind()
        self.request("quiesce")
        self.request("prepare", source="31", sink="32")
        self.request("mute", muted=False)
        self.request("mute", muted=True)
        self.request("quiesce")
        self.request("restore")
        self.request("mute", muted=False)
        self.request("release")
        self.assertEqual(
            self.backend.events,
            [
                ("bind", "/org/freedesktop/ModemManager1/Call/3"),
                ("quiesce",),
                ("prepare", "31", "32"),
                ("mute", False, True),
                ("mute", True, True),
                ("quiesce",),
                ("restore",),
                ("mute", False, False),
                ("cleanup",),
            ],
        )
        self.assertTrue(self.session.closed)
        self.session.close()
        self.assertEqual(self.backend.events.count(("cleanup",)), 1)

    def test_a_second_prepare_cannot_replace_an_undrained_pair(self):
        self.bind()
        self.request("quiesce")
        self.request("prepare", source="31", sink="32")
        with self.assertRaises(RuntimeError):
            self.request("prepare", source="41", sink="42")
        self.assertEqual(sum(e[0] == "prepare" for e in self.backend.events), 1)

    def test_replayed_intent_cannot_override_mute(self):
        self.bind()
        self.request("mute", muted=True)
        with self.assertRaises(RuntimeError):
            self.session.request({"serial": 2, "operation": "mute", "muted": False})
        self.assertNotIn(("mute", False, False), self.backend.events)

    def test_runtime_or_call_change_prevents_action_but_not_cleanup(self):
        self.bind()
        self.backend.valid = False
        with self.assertRaises(RuntimeError):
            self.request("quiesce")
        self.session.close()
        self.assertEqual(self.backend.events[-1], ("cleanup",))
        self.assertNotIn(("quiesce",), self.backend.events)

    def test_uncertain_cleanup_cannot_claim_closed(self):
        self.bind()
        self.backend.fail_cleanup = True
        with self.assertRaises(RuntimeError):
            self.session.close()
        self.assertFalse(self.session.closed)

    def test_unbound_client_cannot_mute_phone(self):
        with self.assertRaises(RuntimeError):
            self.request("mute", muted=True)
        self.assertFalse(self.backend.events)
        self.session.close()
        self.assertFalse(self.backend.events)

    def test_control_schema_has_no_shell_paths_or_other_call(self):
        for payload in (
            {
                "serial": True,
                "operation": "bind",
                "call": "/org/freedesktop/ModemManager1/Call/1",
            },
            {"serial": 1, "operation": "bind", "call": "private destination"},
            {
                "serial": 1,
                "operation": "bind",
                "call": "/org/freedesktop/ModemManager1/Call/1",
                "command": "ignored",
            },
        ):
            with self.subTest(payload=payload), self.assertRaises(RuntimeError):
                self.session.request(payload)
        self.assertFalse(self.backend.events)


if __name__ == "__main__":
    unittest.main()

"""Failure at one cleanup step must not leave the paired process running."""

import json
import socket
import unittest
from types import SimpleNamespace
from unittest.mock import Mock, call, patch

from hardware import Hardware


class HardwareTests(unittest.TestCase):
    def test_validate_accepts_busctl_trailing_newline_and_pins_unique_owner(self):
        h = self.hardware()
        h.config = {"boot": "boot", "kernel": "kernel"}
        h.manifest = {
            "kernel": "kernel",
            "core": {"q6core": "note"},
            "note_sha256": "note",
            "topology": {"note_sha256": "note"},
        }
        h.runtime.require_audio_owner.return_value = "audio-owner"
        h.runtime.mixer.return_value = "off"
        h.runtime.digest.return_value = "note"
        h.bridge = Mock()
        h.bridge.command.side_effect = [
            "MainPID=42\nInvocationID=" + "a" * 32 + "\nActiveState=active\n",
            's ":1.42"\n',
        ]
        with (
            patch("hardware.Path.read_text", return_value="Y\n"),
            patch(
                "hardware.read_root_json",
                return_value={
                    "phase": "ready",
                    "boot": "boot",
                    "audio_pd": "audio-owner",
                },
            ),
        ):
            identity = h.validate()
        self.assertEqual(identity["modem"], 's ":1.42"')

    def test_stop_closes_control_socket_after_child_creation_failed(self):
        h = self.hardware()
        h.stop = Hardware.stop.__get__(h)
        h.control, peer = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        control = h.control
        h.pcm_closed = Mock(return_value=True)
        try:
            h.stop()
            self.assertEqual(control.fileno(), -1)
            self.assertIsNone(h.control)
        finally:
            control.close()
            peer.close()

    def hardware(self):
        h = Hardware.__new__(Hardware)
        h.child = None
        h.control = None
        h.record = {"dirty": True, "controls": {}}
        h.config = {}
        h.runtime = Mock()
        h.save = Mock()
        h.gate = Mock()
        h.inhibit = Mock()
        h.stop = Mock()
        h.restore = Mock()
        return h

    def test_inhibit_requires_an_acknowledged_raw_write(self):
        h = self.hardware()
        h.inhibit = Hardware.inhibit.__get__(h)
        h.mixer = Mock(return_value="off")
        with self.assertRaises(RuntimeError):
            h.inhibit(True)
        h.mixer.assert_called_once_with("VoiceMMode1 Capture Inhibit Switch", "on")
        h.mixer.side_effect = TimeoutError("lost acknowledgment")
        with self.assertRaises(TimeoutError):
            h.inhibit(False)

    def test_transition_hold_precedes_user_gate_and_pair_stop(self):
        h = self.hardware()
        order = Mock()
        order.attach_mock(h.inhibit, "inhibit")
        order.attach_mock(h.gate, "gate")
        order.attach_mock(h.stop, "stop")
        h.quiesce()
        self.assertEqual(
            order.mock_calls, [call.inhibit(True), call.gate(False), call.stop()]
        )

    def test_failed_hold_cannot_restore_native_microphone(self):
        h = self.hardware()
        h.inhibit.side_effect = RuntimeError("inhibit was not acknowledged")
        with self.assertRaises(RuntimeError):
            h.cleanup()
        h.stop.assert_called_once()
        h.restore.assert_not_called()
        self.assertTrue(h.record["dirty"])

    def test_native_mute_releases_hold_only_after_user_state_applies(self):
        for muted in (False, True):
            h = self.hardware()
            h.pcm_closed = Mock(return_value=True)
            order = Mock()
            order.attach_mock(h.inhibit, "inhibit")
            order.attach_mock(h.gate, "gate")
            h.mute(muted, False)
            self.assertEqual(
                order.mock_calls, [call.gate(not muted), call.inhibit(False)]
            )
            h.gate.side_effect = RuntimeError("user mute failed")
            h.inhibit.reset_mock()
            with self.assertRaises(RuntimeError):
                h.mute(muted, False)
            h.inhibit.assert_not_called()

    def test_headset_mute_never_changes_clock_or_inhibit(self):
        h = self.hardware()
        h.control_mute = Mock()
        h.mute(True, True)
        h.control_mute.assert_called_once_with(True)
        h.gate.assert_not_called()
        h.inhibit.assert_not_called()

    def test_cleanup_drops_hold_only_after_muted_restore(self):
        h = self.hardware()
        order = Mock()
        for name in ("inhibit", "gate", "stop", "restore"):
            order.attach_mock(getattr(h, name), name)
        h.cleanup()
        self.assertEqual(
            order.mock_calls,
            [
                call.inhibit(True),
                call.gate(False),
                call.stop(),
                call.restore(),
                call.inhibit(False),
            ],
        )
        self.assertFalse(h.record["dirty"])
        self.assertTrue(h.record["clean"])

    def test_quiesce_stops_pair_even_when_mixer_disappears(self):
        h = self.hardware()
        h.gate.side_effect = OSError("mixer disappeared")
        with self.assertRaises(OSError):
            h.quiesce()
        h.stop.assert_called_once()

    def test_cleanup_stops_owned_process_even_if_boot_validation_fails(self):
        h = self.hardware()
        h.runtime.validate_boot.side_effect = RuntimeError("identity changed")
        with self.assertRaises(RuntimeError):
            h.cleanup()
        h.stop.assert_called_once()
        h.restore.assert_not_called()

    def test_failed_pair_close_never_restores_native_microphone(self):
        h = self.hardware()
        h.stop.side_effect = RuntimeError("close not confirmed")
        with self.assertRaises(RuntimeError):
            h.cleanup()
        h.restore.assert_not_called()
        self.assertTrue(h.record["dirty"])

    def test_stop_requires_both_close_results_and_independent_closed_status(self):
        for closed, results, accepted in (
            (True, [{"drop": 0, "close": 0}] * 2, True),
            (False, [{"drop": 0, "close": 0}] * 2, False),
            (True, [{"drop": 0, "close": 0}], False),
            (True, [{"drop": 0, "close": 0}, {"drop": -5, "close": 0}], False),
        ):
            h = self.hardware()
            h.stop = Hardware.stop.__get__(h)
            child = h.child = Mock()
            child.poll.return_value = None
            child.communicate.return_value = (
                json.dumps(
                    {
                        "buffers_discarded": True,
                        "transmit_gate_restored": True,
                        "close_results": results,
                    }
                ),
                "",
            )
            h.control = Mock()
            h.pcm_closed = Mock(return_value=closed)
            with self.subTest(closed=closed, results=results):
                if accepted:
                    h.stop()
                    self.assertIsNone(h.child)
                else:
                    with self.assertRaises(RuntimeError):
                        h.stop()
                child.terminate.assert_called_once()

    def test_missing_or_malformed_close_receipt_retains_uncertain_ownership(self):
        for output in ("", "truncated", "null", "[]"):
            with self.subTest(output=output):
                h = self.hardware()
                h.stop = Hardware.stop.__get__(h)
                child = h.child = Mock()
                child.poll.return_value = 1
                child.communicate.return_value = (output, "")
                control = h.control = Mock()
                h.pcm_closed = Mock(return_value=True)
                with self.assertRaisesRegex(RuntimeError, "cleanup receipt"):
                    h.stop()
                self.assertIs(h.child, child)
                self.assertTrue(h.record["dirty"])
                self.assertIsNone(h.control)
                control.close.assert_called_once()

    def test_repeated_headset_prepare_keeps_original_native_values(self):
        h = self.hardware()
        h.restore = Hardware.restore.__get__(h)
        h.child = None
        h.pcm_closed = Mock(return_value=True)
        h.bridge = Mock()
        h.check = Mock()
        h.control_mute = Mock()
        h.args = SimpleNamespace(bridge_script="bridge", library="alsa")
        h.config = {"kernel": "/nix/store/kernel"}
        h.call = "/org/freedesktop/ModemManager1/Call/1"
        controls = {
            "SpkrLeft Amplifier Playback Switch": "on",
            "SpkrRight Amplifier Playback Switch": "off",
            "TX DMIC MUX0": "1",
        }
        original = controls.copy()
        order = []
        h.inhibit.side_effect = lambda value: order.append(("inhibit", value))
        h.gate.side_effect = lambda value: order.append(("gate", value))

        def mixer(name, value=None):
            if value is not None:
                order.append((name, value))
                controls[name] = value
            return controls[name]

        h.mixer = mixer
        with (
            patch("hardware.subprocess.Popen") as spawn,
            patch("hardware.select.select", return_value=([1], [], [])),
            patch("hardware.os.read", return_value=b"1"),
        ):

            def start_pair(*args, **kwargs):
                self.assertEqual(order[-2:], [("gate", False), ("inhibit", False)])
                self.assertEqual(controls["TX DMIC MUX0"], "0")
                order.append(("spawn", True))
                return Mock()

            spawn.side_effect = start_pair
            h.prepare("21", "22")
            h.control.close()
            h.child = None  # the preceding pair-close has been acknowledged
            h.prepare("31", "32")
            h.control.close()
            h.child = None
        before_restore = len(order)
        h.restore()
        self.assertEqual(
            order[before_restore : before_restore + 2],
            [("inhibit", True), ("gate", False)],
        )
        self.assertEqual(controls, original)


if __name__ == "__main__":
    unittest.main()

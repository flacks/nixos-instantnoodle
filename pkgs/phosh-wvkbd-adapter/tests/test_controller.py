import signal
import unittest

from phosh_wvkbd_adapter import (
    KeyboardController,
    OskInterface,
    apply_input_method_state,
)


class FakeProcess:
    def __init__(self, returncode=None):
        self.returncode = returncode
        self.signals = []

    def send_signal(self, sent_signal):
        self.signals.append(sent_signal)


class KeyboardControllerTests(unittest.TestCase):
    def test_show_sends_usr2_and_records_visible(self):
        process = FakeProcess()
        controller = KeyboardController(process)

        changed = controller.set_visible(True)

        self.assertTrue(changed)
        self.assertTrue(controller.visible)
        self.assertEqual(process.signals, [signal.SIGUSR2])

    def test_hide_sends_usr1_and_records_hidden(self):
        process = FakeProcess()
        controller = KeyboardController(process, visible=True)

        changed = controller.set_visible(False)

        self.assertTrue(changed)
        self.assertFalse(controller.visible)
        self.assertEqual(process.signals, [signal.SIGUSR1])

    def test_repeated_state_is_idempotent(self):
        process = FakeProcess()
        controller = KeyboardController(process)

        changed = controller.set_visible(False)

        self.assertFalse(changed)
        self.assertEqual(process.signals, [])

    def test_dead_keyboard_rejects_visibility_change(self):
        process = FakeProcess(returncode=1)
        controller = KeyboardController(process)

        with self.assertRaisesRegex(RuntimeError, "wvkbd is not running"):
            controller.set_visible(True)

    def test_dbus_interface_exposes_and_changes_visible(self):
        process = FakeProcess()
        controller = KeyboardController(process)
        interface = OskInterface(controller)

        self.assertFalse(interface.Visible)
        interface.SetVisible(True)

        self.assertTrue(interface.Visible)
        self.assertEqual(process.signals, [signal.SIGUSR2])

    def test_input_method_activation_shows_keyboard_and_updates_dbus_state(self):
        process = FakeProcess()
        controller = KeyboardController(process)
        interface = OskInterface(controller)

        apply_input_method_state("active", interface)

        self.assertTrue(interface.Visible)
        self.assertEqual(process.signals, [signal.SIGUSR2])

    def test_input_method_deactivation_hides_keyboard_and_updates_dbus_state(self):
        process = FakeProcess()
        controller = KeyboardController(process, visible=True)
        interface = OskInterface(controller)

        apply_input_method_state("inactive", interface)

        self.assertFalse(interface.Visible)
        self.assertEqual(process.signals, [signal.SIGUSR1])

    def test_invalid_input_method_state_is_rejected(self):
        process = FakeProcess()
        interface = OskInterface(KeyboardController(process))

        with self.assertRaisesRegex(ValueError, "input-method state"):
            apply_input_method_state("unknown", interface)


if __name__ == "__main__":
    unittest.main()

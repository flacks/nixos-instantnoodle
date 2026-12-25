import unittest
from dbus_next import Variant
from discovery import ADAPTER, DEVICE
from battery import BATTERY, frame
from test_discovery import device, objects

TARGET = "/org/bluez/hci0/dev_test"


class Battery(unittest.TestCase):
    def setUp(self):
        self.data = objects(False)
        self.data[TARGET] = device(connected=True)
        self.data[TARGET][DEVICE].update({
            "Paired": Variant("b", True), "ServicesResolved": Variant("b", True),
            "Blocked": Variant("b", False),
        })
        self.data[TARGET][BATTERY] = {"Percentage": Variant("y", 64)}
        self.data["/other"] = {BATTERY: {"Percentage": Variant("y", 42)}}

    def test_exact_selection(self):
        self.assertEqual(frame(self.data, TARGET), b"BAT1 64\n")
        for target in ("", "/other", TARGET + "2", None):
            self.assertEqual(frame(self.data, target), b"BAT1 -\n")

    def test_unpaired_disconnected_removed_or_blocked(self):
        for key in ("Connected", "Paired", "ServicesResolved", "Blocked"):
            p = self.data[TARGET][DEVICE]
            old = p.pop(key)
            self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")
            p[key] = Variant("b", not old.value)
            self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")
            p[key] = old
        del self.data[TARGET]
        self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")

    def test_no_cached_or_unrelated_values(self):
        for prop in (None, Variant("y", 101), Variant("s", "private"), Variant("b", True)):
            self.data[TARGET][BATTERY]["Percentage"] = prop
            self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")
        self.data[TARGET][BATTERY]["Percentage"] = Variant("y", 0)
        self.assertEqual(frame(self.data, TARGET), b"BAT1 0\n")
        self.data[TARGET][DEVICE]["UUIDs"] = Variant("as", ["unrelated"])
        self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")

    def test_radio_loss(self):
        del self.data["/org/bluez/hci0"][ADAPTER]
        self.assertEqual(frame(self.data, TARGET), b"BAT1 -\n")

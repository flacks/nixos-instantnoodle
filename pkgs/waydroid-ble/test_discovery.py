import unittest
import asyncio

from dbus_next import Variant

from discovery import ADAPTER, DEVICE, MANAGER, SERVICES, scan

A = "/org/bluez/hci0"
SERVICE = "00003081-0000-1000-8000-00805f9b34fb"


def device(service=SERVICE, adapter=A, connected=False):
    return {DEVICE: {
        "Adapter": Variant("o", adapter),
        "Connected": Variant("b", connected),
        "RSSI": Variant("n", -52),
        "UUIDs": Variant("as", [service]),
    }}


def objects(scanning, **devices):
    return {A: {ADAPTER: {"Powered": Variant("b", True),
                          "Discovering": Variant("b", scanning)}}, **devices}


async def immediate(_):
    pass


class Discovery(unittest.IsolatedAsyncioTestCase):
    async def asyncSetUp(self):
        self.before = objects(False, cached=device())
        self.after = objects(True, cached=device())
        self.events = []
        self.fail = None

    async def call(self, path, interface, member, signature="", body=None):
        self.events.append(member)
        if member == self.fail:
            raise RuntimeError()
        if member == "GetManagedObjects":
            self.assertEqual((path, interface), ("/", MANAGER))
            return [self.before if len(self.events) == 1 else self.after]
        self.assertEqual((path, interface), (A, ADAPTER))
        self.assertIn(member, {"StartDiscovery", "StopDiscovery", "SetDiscoveryFilter"})
        if member == "SetDiscoveryFilter":
            self.assertEqual(signature, "a{sv}")
            self.assertEqual(body[0]["Transport"].value, "le")
            self.assertEqual(set(body[0]["UUIDs"].value), SERVICES)
            self.assertIn(SERVICE, SERVICES)

    async def test_candidate(self):
        self.after["new"] = device(SERVICE.upper())
        self.assertEqual(await scan(self.call, immediate), "candidate")
        self.assertEqual(self.events, ["GetManagedObjects", "SetDiscoveryFilter",
                                      "StartDiscovery", "GetManagedObjects", "StopDiscovery"])

    async def test_cached_foreign_missing_and_unrelated(self):
        self.after.update(other=device(adapter="/other"), incomplete=device(), different=device("other"))
        del self.after["incomplete"][DEVICE]["RSSI"]
        self.assertEqual(await scan(self.call, immediate), "absent")

    async def test_busy(self):
        self.after["new"] = device(connected=True)
        self.assertEqual(await scan(self.call, immediate), "busy")

    async def test_ambiguous(self):
        self.after.update(one=device(), two=device())
        self.assertEqual(await scan(self.call, immediate), "ambiguous")

    async def test_existing_discovery(self):
        self.before = objects(True)
        self.assertEqual(await scan(self.call, immediate), "adapter-unavailable")
        self.assertEqual(self.events, ["GetManagedObjects"])

    async def test_interruption(self):
        self.after = {}
        self.assertEqual(await scan(self.call, immediate), "interrupted")
        self.assertEqual(self.events[-1], "StopDiscovery")

    async def test_start_failure(self):
        self.fail = "StartDiscovery"
        with self.assertRaises(RuntimeError):
            await scan(self.call, immediate)
        self.assertNotIn("StopDiscovery", self.events)

    async def test_cancel(self):
        async def cancel(_):
            raise asyncio.CancelledError()
        with self.assertRaises(asyncio.CancelledError):
            await scan(self.call, cancel)
        self.assertEqual(self.events[-1], "StopDiscovery")

"""Host discovery feasibility check. No connection, pairing or Android access."""
import asyncio
import sys

from dbus_next import BusType, Message, MessageType, Variant
from dbus_next.aio import MessageBus

ADAPTER = "org.bluez.Adapter1"
DEVICE = "org.bluez.Device1"
MANAGER = "org.freedesktop.DBus.ObjectManager"
# Stock Flipper Zero serial profile advertises 0x3080 OR the hardware color.
SERVICES = frozenset(f"0000308{i}-0000-1000-8000-00805f9b34fb" for i in range(4))


def prop(obj, name, signature):
    value = obj.get(name)
    return value.value if isinstance(value, Variant) and value.signature == signature else None


def live_devices(objects, adapter):
    for path, interfaces in objects.items():
        obj = interfaces.get(DEVICE, {})
        if prop(obj, "Adapter", "o") != adapter or prop(obj, "RSSI", "n") is None:
            continue
        yield path, obj


def observe(objects, adapter, cached):
    """Accept only fresh observations on the chosen adapter.

    BlueZ merges discovery filters. Validate every object locally. A matching
    service and fresh RSSI provide a hint for a picker, never authorization.
    """
    candidates = []
    for path, obj in live_devices(objects, adapter):
        if path in cached:
            continue
        if any(uuid.lower() in SERVICES for uuid in prop(obj, "UUIDs", "as") or []):
            candidates.append(obj)
    if not candidates:
        return "absent"
    if len(candidates) > 1:
        return "ambiguous"
    if prop(candidates[0], "Connected", "b") is not False:
        return "busy"
    return "candidate"


async def scan(call, pause=asyncio.sleep):
    async def snapshot():
        return (await call("/", MANAGER, "GetManagedObjects"))[0]

    objects = await snapshot()
    choices = [path for path, obj in objects.items() if ADAPTER in obj]
    if len(choices) != 1:
        return "adapter-unavailable"
    adapter = choices[0]
    props = objects[adapter][ADAPTER]
    if prop(props, "Powered", "b") is not True or prop(props, "Discovering", "b") is not False:
        return "adapter-unavailable"
    cached = {path for path, _ in live_devices(objects, adapter)}
    del objects
    options = {"Transport": Variant("s", "le"), "UUIDs": Variant("as", sorted(SERVICES))}
    await call(adapter, ADAPTER, "SetDiscoveryFilter", "a{sv}", [options])
    await call(adapter, ADAPTER, "StartDiscovery")
    try:
        await pause(10)
        current = await snapshot()
        if prop(current.get(adapter, {}).get(ADAPTER, {}), "Discovering", "b") is not True:
            return "interrupted"
        return observe(current, adapter, cached)
    finally:
        await call(adapter, ADAPTER, "StopDiscovery")


async def main():
    bus = await MessageBus(bus_type=BusType.SYSTEM).connect()

    async def call(path, interface, member, signature="", body=None):
        reply = await asyncio.wait_for(bus.call(Message(
            destination="org.bluez", path=path, interface=interface,
            member=member, signature=signature, body=body or [],
        )), 3)
        if reply is None or reply.message_type != MessageType.METHOD_RETURN:
            raise RuntimeError("BlueZ request failed")
        return reply.body

    try:
        return await scan(call)
    finally:
        bus.disconnect()


if __name__ == "__main__":
    if sys.argv[1:] != ["--discover"]:
        sys.exit("Pass --discover for a single 10-second LE check")
    try:
        print(asyncio.run(asyncio.wait_for(main(), 30)))
    except (OSError, RuntimeError, TimeoutError):
        sys.exit("Discovery unavailable")

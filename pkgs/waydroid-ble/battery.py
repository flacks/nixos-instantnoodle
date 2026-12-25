"""One host-selected peripheral, one read-only guest response, no listeners."""
import asyncio
import sys
from dbus_next import BusType, Message, MessageType
from dbus_next.aio import MessageBus

from discovery import ADAPTER, DEVICE, MANAGER, SERVICES, prop

# The advertising UUID may disappear when BlueZ replaces it with the
# resolved services. The serial profile stores the GATT UUID LSB first.
SERIAL = "8fe5b3d5-2e7f-4a98-2a48-7acc60fe0000"
MATCHING = SERVICES | {SERIAL}
BATTERY = "org.bluez.Battery1"
UNKNOWN = b"BAT1 -\n"


def frame(objects, selected):
    """Never look up a different peripheral when the selected one is gone."""
    item = objects.get(selected, {})
    d = item.get(DEVICE, {})
    adapter = prop(d, "Adapter", "o")
    a = objects.get(adapter, {}).get(ADAPTER, {})
    if (prop(a, "Powered", "b") is not True or prop(d, "Blocked", "b") is not False
            or not all(prop(d, k, "b") is True for k in ("Paired", "Connected", "ServicesResolved"))
            or not any(x.lower() in MATCHING for x in prop(d, "UUIDs", "as") or [])):
        return UNKNOWN
    level = prop(item.get(BATTERY, {}), "Percentage", "y")
    if type(level) is not int or not 0 <= level <= 100:
        return UNKNOWN
    return f"BAT1 {level}\n".encode("ascii")


async def read(selected):
    bus = await MessageBus(bus_type=BusType.SYSTEM).connect()
    try:
        reply = await bus.call(Message(destination="org.bluez", path="/",
                                       interface=MANAGER, member="GetManagedObjects"))
        if (reply is None or reply.message_type != MessageType.METHOD_RETURN
                or reply.signature != "a{oa{sa{sv}}}"):
            return UNKNOWN
        return frame(reply.body[0], selected)
    finally:
        bus.disconnect()


if __name__ == "__main__":
    if sys.argv[1:] != ["--read-selected"]:
        sys.exit("Provide the locally selected BlueZ object path on standard input.")
    # This input comes from the owner on Linux. The guest only receives stdout.
    selected = sys.stdin.buffer.readline(256)
    result = UNKNOWN
    if selected.startswith(b"/org/bluez/") and selected.endswith(b"\n") and selected.isascii():
        try:
            result = asyncio.run(asyncio.wait_for(read(selected[:-1].decode("ascii")), 3))
        except (OSError, RuntimeError, TimeoutError):
            pass
    sys.stdout.buffer.write(result)

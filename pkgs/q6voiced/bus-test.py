"""Exercise the real daemon's bus ownership and repeat-call lifecycle.

Only ALSA entry points are stubbed. No system bus or audio hardware is used.
"""

import asyncio
import os
import subprocess
import sys
from pathlib import Path
from xml.sax.saxutils import escape

from dbus_next import Message, MessageType, Variant
from dbus_next.aio import MessageBus

MM = "org.freedesktop.ModemManager1"
VOICE = MM + ".Modem.Voice"
CALL = MM + ".Call"
MODEM = "/org/freedesktop/ModemManager1/Modem/0"
PATH = "/org/freedesktop/ModemManager1/Call/"


async def run(address):
    owner = await MessageBus(bus_address=address).connect()
    outsider = await MessageBus(bus_address=address).connect()
    await owner.request_name(MM)
    states = {PATH + "0": 4, PATH + "99": 7}
    queries = []

    def get_state(message):
        if message.member == "GetManagedObjects":
            assert message.destination in (owner.unique_name, outsider.unique_name)
            objects = {
                MODEM: {VOICE: {"Calls": Variant("ao", sorted(states))}},
                MODEM + "0": {VOICE: {"Calls": Variant("s", "invalid type")}},
                MODEM + "1": {MM + ".Modem": {"Calls": Variant("ao", [PATH + "123"])}},
            }
            return Message.new_method_return(message, "a{oa{sa{sv}}}", [objects])
        if (
            message.interface == "org.freedesktop.DBus.Properties"
            and message.member == "Get"
        ):
            assert message.body == [CALL, "State"]
            assert message.destination in (owner.unique_name, outsider.unique_name)
            queries.append(message.path)
            if message.path not in states:
                return Message.new_error(
                    message, "org.freedesktop.DBus.Error.UnknownObject", "Call deleted"
                )
            return Message.new_method_return(
                message, "v", [Variant("i", states[message.path])]
            )

    owner.add_message_handler(get_state)
    outsider.add_message_handler(get_state)
    env = dict(os.environ, DBUS_SYSTEM_BUS_ADDRESS=address)
    process = await asyncio.create_subprocess_exec(
        sys.argv[1],
        "hw:test,0",
        env=env,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
    )
    counts = {"TEST OPEN": 0, "TEST CLOSE": 0}

    async def read():
        while line := await process.stdout.readline():
            key = line.decode().strip()
            if key in counts:
                counts[key] += 1

    reader = asyncio.create_task(read())

    async def wait(opened, closed):
        try:
            async with asyncio.timeout(5):
                while counts != {"TEST OPEN": opened, "TEST CLOSE": closed}:
                    assert process.returncode is None, await process.stderr.read()
                    await asyncio.sleep(0.02)
        except TimeoutError as error:
            raise AssertionError(
                ("PCM counts", counts, "expected", opened, closed)
            ) from error

    async def signal(bus, path, interface, member, signature, body):
        await bus.send(
            Message(
                path=path,
                interface=interface,
                member=member,
                message_type=MessageType.SIGNAL,
                signature=signature,
                body=body,
            )
        )

    async def added(n):
        path = PATH + str(n)
        states[path] = 3
        await signal(owner, MODEM, VOICE, "CallAdded", "o", [path])

    async def state(bus, n, old, new):
        await signal(bus, PATH + str(n), CALL, "StateChanged", "iiu", [old, new, 0])

    async def deleted(n):
        states.pop(PATH + str(n), None)
        await signal(owner, MODEM, VOICE, "CallDeleted", "o", [PATH + str(n)])

    try:
        # An active call predates the daemon; no CallAdded signal is emitted.
        await wait(2, 0)
        async with asyncio.timeout(5):
            while len(queries) < 2:
                await asyncio.sleep(0.02)
        assert set(queries) == {PATH + "0", PATH + "99"}
        await deleted(0)
        await wait(2, 2)
        await added(1)
        await wait(4, 2)
        await state(owner, 1, 3, 4)
        await added(2)
        await deleted(2)
        await state(owner, 1, 4, 5)
        await asyncio.sleep(0.15)
        assert counts == {"TEST OPEN": 4, "TEST CLOSE": 2}
        await deleted(1)
        await wait(4, 4)
        await added(3)
        await wait(6, 4)
        states.clear()
        await owner.release_name(MM)
        await wait(6, 6)
        await state(owner, 4, 0, 4)  # Old unique sender no longer owns MM.
        await state(outsider, 5, 0, 4)
        await asyncio.sleep(0.15)
        assert counts == {"TEST OPEN": 6, "TEST CLOSE": 6}
        await outsider.request_name(MM)
        await state(outsider, 6, 0, 4)
        await wait(8, 6)
        outsider.disconnect()
        await outsider.wait_for_disconnect()
        await wait(8, 8)
        states[PATH + "7"] = 4
        await owner.request_name(MM)
        await wait(10, 8)
        await deleted(7)
        await wait(10, 10)
        states[PATH + "8"] = 4
        await signal(
            owner,
            "/org/freedesktop/ModemManager1",
            "org.freedesktop.DBus.ObjectManager",
            "InterfacesAdded",
            "oa{sa{sv}}",
            [MODEM, {VOICE: {}}],
        )
        await wait(12, 10)
        return process, reader, counts, owner
    except BaseException:
        process.kill()
        await process.wait()
        await reader
        owner.disconnect()
        outsider.disconnect()
        raise


async def main():
    config = Path("bus-test.conf")
    config.write_text(
        "<busconfig><type>session</type><listen>unix:tmpdir="
        + escape(str(Path.cwd()))
        + '</listen><auth>EXTERNAL</auth><policy context="default">'
        '<allow own="*"/><allow send_destination="*"/>'
        '<allow receive_sender="*"/></policy></busconfig>'
    )
    daemon = subprocess.Popen(
        [
            "dbus-daemon",
            "--config-file=" + str(config),
            "--nofork",
            "--print-address=1",
        ],
        stdout=subprocess.PIPE,
        text=True,
    )
    process = reader = owner = None
    try:
        address = daemon.stdout.readline().strip()
        assert address.startswith("unix:"), "Private bus did not start"
        process, reader, counts, owner = await run(address)
        daemon.terminate()
        async with asyncio.timeout(5):
            assert await process.wait() == 0
            await reader
        assert counts == {"TEST OPEN": 12, "TEST CLOSE": 12}, counts
        print(
            "q6voiced private bus: startup discovery, CallDeleted, repeated calls, hold, owner loss and disconnect passed"
        )
    finally:
        if process and process.returncode is None:
            process.kill()
            await process.wait()
        if owner:
            owner.disconnect()
            try:
                await owner.wait_for_disconnect()
            except EOFError:
                pass  # The final scenario deliberately terminates the bus.
        if daemon.poll() is None:
            daemon.terminate()
        daemon.wait(timeout=5)
        daemon.stdout.close()
        config.unlink()


asyncio.run(main())

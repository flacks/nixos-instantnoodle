"""Run the actual C daemon lifecycle against a private ModemManager bus.

No system bus, radio, subscriber data or speech is used. Only QRTR is replaced
by the C harness; bearer creation, proxy lifetime and cleanup use libmm-glib.
"""

import asyncio
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile
from xml.sax.saxutils import escape

from dbus_next import Message, MessageType, Variant
from dbus_next.aio import MessageBus

MM = "org.freedesktop.ModemManager1"
MODEM = "/org/freedesktop/ModemManager1/Modem/0"
ROOT = "/org/freedesktop/ModemManager1"
DATA = ROOT + "/Bearer/1"
OWNED = ROOT + "/Bearer/2"
FOREIGN_IMS = ROOT + "/Bearer/3"


async def scenario(address, kind, state):
    owner = await MessageBus(bus_address=address).connect()
    replacement = await MessageBus(bus_address=address).connect()
    await owner.request_name(MM)
    bearers = {DATA: "internet", FOREIGN_IMS: "ims"}
    requests = []
    enumerated = asyncio.Event()
    created = asyncio.Event()
    connected = asyncio.Event()
    succeeded = asyncio.Event()
    delayed = []
    handler_errors = []
    deferred = kind.startswith("deferred_")
    late_modem = kind in ("retry_eps_update", "retry_eps_cancelled")
    publish = kind.startswith("publish_")
    modem_present = not late_modem and kind not in ("no_modem", "publish_late")
    modem_state = 5 if deferred or late_modem or publish else 8  # ENABLING / REGISTERED
    if kind == "deferred_disconnecting":
        modem_state = 9
    bearer_connected = False

    def modem_properties():
        return {
            "Ports": Variant("a(su)", [["qrtr3", 6]]),
            "Bearers": Variant("ao", list(bearers)),
            "State": Variant("i", modem_state),
        }

    def bearer_properties(path):
        return {
            "Connected": Variant("b", path == OWNED and bearer_connected),
            "Properties": Variant("a{sv}", {"apn": Variant("s", bearers[path])}),
            "Ip4Config": Variant("a{sv}", {}),
            "Ip6Config": Variant("a{sv}", {"method": Variant("u", 2), "address": Variant("s", "2001:db8::2")}
                if kind == "cached_address_reuse" and path == OWNED and bearer_connected else {}),
        }

    async def properties_changed(*, state_only=False):
        await owner.send(
            Message(
                path=MODEM,
                interface="org.freedesktop.DBus.Properties",
                member="PropertiesChanged",
                message_type=MessageType.SIGNAL,
                signature="sa{sv}as",
                body=[MM + ".Modem", {"State": Variant("i", modem_state)} if state_only else modem_properties(), []],
            )
        )

    async def finish_create(message):
        if kind == "create_in_flight":
            await asyncio.sleep(0.25)
        bearers[OWNED] = "ims"
        if kind == "create_reply_lost":
            await owner.send(
                Message.new_error(message, "org.freedesktop.DBus.Error.NoReply", "test")
            )
            return
        await owner.send(Message.new_method_return(message, "o", [OWNED]))
        await properties_changed()

    async def finish_connect(message):
        nonlocal bearer_connected
        attempts = sum(r[0] == "connect" for r in requests)
        if (kind.startswith("retry_") and attempts == 1) or kind == "permanent_error":
            code = "Cancelled" if kind.startswith("retry_") else "Failed"
            if kind == "retry_eps_update":
                code = "Retry"
            await owner.send(
                Message.new_error(message, MM + ".Error.Core." + code, "test")
            )
            return
        if modem_state not in (8, 10, 11):
            handler_errors.append("Connect submitted before cellular registration")
            await owner.send(
                Message.new_error(message, MM + ".Error.Core.Cancelled", "test")
            )
            return
        if kind == "connect_in_flight":
            await asyncio.sleep(0.25)
        first_connect = not bearer_connected
        bearer_connected = True
        if kind == "cached_address_reuse" and first_connect:
            await owner.send(
                Message(
                    path=OWNED,
                    interface="org.freedesktop.DBus.Properties",
                    member="PropertiesChanged",
                    message_type=MessageType.SIGNAL,
                    signature="sa{sv}as",
                    body=[MM + ".Bearer", {
                        "Connected": Variant("b", True),
                        "Ip6Config": Variant("a{sv}", {"method": Variant("u", 2), "address": Variant("s", "2001:db8::2")}),
                    }, []],
                )
            )
        # Reusing an already connected bearer succeeds without a new IP change.
        if kind == "reconnect_after_disconnect":
            await owner.send(
                Message(
                    path=OWNED,
                    interface="org.freedesktop.DBus.Properties",
                    member="PropertiesChanged",
                    message_type=MessageType.SIGNAL,
                    signature="sa{sv}as",
                    body=[MM + ".Bearer", {"Connected": Variant("b", True)}, []],
                )
            )
        await owner.send(Message.new_method_return(message))
        succeeded.set()

    async def finish_disconnect(message):
        # QMI disconnect can outlast the old five-second D-Bus timeout.
        await asyncio.sleep(5.25 if kind == "slow_disconnect" else 0.05)
        # A Disconnect reply can precede Connected=false publication. Leave
        # the old cached true value to exercise that real libmm-glib ordering.
        await owner.send(Message.new_method_return(message))

    def handle(message):
        if message.message_type != MessageType.METHOD_CALL:
            return
        if message.member == "GetManagedObjects":
            enumerated.set()
            objects = {MODEM: {MM + ".Modem": modem_properties()}}
            if not modem_present:
                objects = {}
            return Message.new_method_return(message, "a{oa{sa{sv}}}", [objects])
        if message.member == "Introspect" and message.path == OWNED:
            assert message.destination == owner.unique_name
            requests.append(("inspect_owned", message.destination))
            if kind == "object_query_error":
                return Message.new_error(message, MM + ".Error.Core.Failed", "test")
            xml = (
                '<node><interface name="' + MM + '.Bearer"/></node>'
                if OWNED in bearers
                else "<node/>"
            )
            return Message.new_method_return(message, "s", [xml])
        if message.member == "GetAll":
            props = (
                modem_properties()
                if message.path == MODEM
                else bearer_properties(message.path)
                if message.path in bearers
                else {}
            )
            return Message.new_method_return(message, "a{sv}", [props])
        if message.member == "CreateBearer":
            requests.append(("create", message.destination))
            created.set()
            delayed.append(asyncio.create_task(finish_create(message)))
            return True
        if message.member == "Connect":
            requests.append(("connect", message.path))
            connected.set()
            delayed.append(asyncio.create_task(finish_connect(message)))
            return True
        if message.member == "Disconnect":
            assert message.destination == owner.unique_name
            assert message.path == OWNED
            requests.append(("disconnect", message.path))
            if kind in ("slow_disconnect", "reconnect_after_disconnect"):
                delayed.append(asyncio.create_task(finish_disconnect(message)))
                return True
            if kind == "bearer_removed":
                return Message.new_error(
                    message, "org.freedesktop.DBus.Error.UnknownObject", "test"
                )
            if kind == "disconnect_error":
                return Message.new_error(message, MM + ".Error.Core.Failed", "test")
            if kind in (
                "object_removed_unknown_method",
                "object_query_error",
                "unknown_method_present",
            ):
                return Message.new_error(
                    message, "org.freedesktop.DBus.Error.UnknownMethod", "test"
                )
            return Message.new_method_return(message)
        if message.member == "DeleteBearer":
            assert message.destination == owner.unique_name
            assert message.body == [OWNED]
            requests.append(("delete", message.body[0]))
            if kind == "bearer_removed":
                return Message.new_error(message, MM + ".Error.Core.NotFound", "test")
            if kind == "delete_error":
                return Message.new_error(message, MM + ".Error.Core.Failed", "test")
            bearers.pop(OWNED, None)
            if kind == "delete_removed_unknown_method":
                return Message.new_error(
                    message, "org.freedesktop.DBus.Error.UnknownMethod", "test"
                )
            return Message.new_method_return(message)

    def reject_replacement(message):
        if message.member in ("Disconnect", "DeleteBearer", "CreateBearer", "Connect"):
            handler_errors.append("Cleanup reached the replacement ModemManager")
            return Message.new_error(message, MM + ".Error.Core.Failed", "test")
        if message.member == "GetManagedObjects":
            return Message.new_method_return(message, "a{oa{sa{sv}}}", [{}])
        if message.member == "GetAll":
            return Message.new_error(
                message, "org.freedesktop.DBus.Error.UnknownObject", "old owner object"
            )

    def checked_handle(message):
        try:
            return handle(message)
        except Exception as error:
            handler_errors.append(str(error))
            return Message.new_error(message, MM + ".Error.Core.Failed", "test fixture")

    owner.add_message_handler(checked_handle)
    replacement.add_message_handler(reject_replacement)
    env = dict(
        os.environ, DBUS_SYSTEM_BUS_ADDRESS=address, QVD_STATE_DIRECTORY=str(state)
    )
    if kind == "reconnect_after_disconnect":
        env["QVD_TEST_RECONNECT"] = "1"
    if kind == "cached_address_reuse":
        env["QVD_TEST_REUSE"] = "1"
    env.pop("QVD_WAIT_FOR_REGISTRATION", None)
    if publish:
        env["QVD_WAIT_FOR_REGISTRATION"] = "1"
    process = await asyncio.create_subprocess_exec(
        sys.argv[1],
        env=env,
        stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.PIPE,
    )
    try:
        if kind == "dirty_start":
            output, error = await asyncio.wait_for(process.communicate(), 8)
            assert process.returncode == 1, (output, error)
            assert not requests
            assert (state / "unclean").exists()
            return
        if publish:
            # The fake server issues Start Connection as soon as IMSD is
            # published. The radio briefly registers during EPS power down.
            await asyncio.wait_for(enumerated.wait(), 5)
            if not modem_present:
                modem_present = True
                await owner.send(Message.new_signal(
                    ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", "oa{sa{sv}}",
                    [MODEM, {MM + ".Modem": modem_properties()}],
                ))
            modem_state = 8
            await properties_changed(state_only=True)
            await asyncio.sleep(0.15)
            modem_state = 7
            await properties_changed(state_only=True)
            await asyncio.sleep(1.1)
            assert not requests, requests
            modem_state = 8
            await properties_changed(state_only=True)
            if kind == "publish_stop":
                process.send_signal(signal.SIGTERM)
                output, error = await asyncio.wait_for(process.communicate(), 5)
                assert process.returncode == 0 and not output and not requests, (output, error, requests)
                assert not (state / "unclean").exists()
                return
            if kind == "publish_removed":
                await owner.send(Message.new_signal(
                    ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesRemoved", "oas",
                    [MODEM, [MM + ".Modem"]],
                ))
                await asyncio.sleep(1.1)
                assert not requests, requests
                await owner.send(Message.new_signal(
                    ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", "oa{sa{sv}}",
                    [MODEM, {MM + ".Modem": modem_properties()}],
                ))
        assert await asyncio.wait_for(process.stdout.readline(), 5) == b"STARTED\n"
        if publish:
            await asyncio.wait_for(succeeded.wait(), 5)
            for modem_state in (7, 8, 10, 11):
                await properties_changed(state_only=True)
            await asyncio.sleep(1.1)
            assert [r[0] for r in requests] == ["create", "connect"], requests
        if late_modem:
            modem_present = True
            await owner.send(Message.new_signal(
                ROOT, "org.freedesktop.DBus.ObjectManager", "InterfacesAdded", "oa{sa{sv}}",
                [MODEM, {MM + ".Modem": modem_properties()}],
            ))
        if kind != "no_modem":
            await asyncio.wait_for(created.wait(), 5)
        if late_modem:
            modem_state = 8
            await properties_changed(state_only=True)
        if deferred:
            # Let the real proxies finish CreateBearer while still unready.
            await asyncio.sleep(0.15)
            assert not connected.is_set(), requests
            if kind == "deferred_bearer_removed":
                bearers.pop(OWNED)
                await properties_changed()
            if kind == "deferred_modem_removed":
                await owner.send(
                    Message(
                        path=ROOT,
                        interface="org.freedesktop.DBus.ObjectManager",
                        member="InterfacesRemoved",
                        message_type=MessageType.SIGNAL,
                        signature="oas",
                        body=[MODEM, [MM + ".Modem"]],
                    )
                )
            if kind == "deferred_owner_changed":
                await owner.release_name(MM)
                await replacement.request_name(MM)
            if kind != "deferred_stop":
                modem_state = 8
                await properties_changed()
            if kind in ("deferred_enabling", "deferred_disconnecting"):
                await asyncio.wait_for(connected.wait(), 5)
            else:
                await asyncio.sleep(0.15)
                assert not connected.is_set(), requests
        elif kind not in ("no_modem", "create_in_flight", "create_reply_lost"):
            await asyncio.wait_for(connected.wait(), 5)
        if kind == "retry_disabled" or late_modem:
            modem_state = 7 if late_modem else 3
            await properties_changed(state_only=True)
            await asyncio.sleep(2.2)
            assert sum(r[0] == "connect" for r in requests) == 1, requests
            modem_state = 8
            await properties_changed(state_only=True)
        if kind == "retry_owner_changed":
            await owner.release_name(MM)
            await replacement.request_name(MM)
            await asyncio.sleep(2.2)
            assert sum(r[0] == "connect" for r in requests) == 1, requests
        if kind in ("retry_cancelled", "retry_disabled") or late_modem:
            await asyncio.wait_for(succeeded.wait(), 5)
            assert sum(r[0] == "connect" for r in requests) == 2, requests
        if kind == "permanent_error":
            for modem_state in (10, 11, 8):
                await properties_changed()
            await asyncio.sleep(2.2)
            assert sum(r[0] == "connect" for r in requests) == 1, requests
        if kind == "cached_address_reuse":
            await asyncio.wait_for(succeeded.wait(), 5)
            assert await asyncio.wait_for(process.stdout.readline(), 2) == b"ADDRESS 0 0 0 2001:db8::2\n"
            succeeded.clear()
            process.send_signal(signal.SIGUSR1)
            await asyncio.wait_for(succeeded.wait(), 5)
            try:
                replay = await asyncio.wait_for(process.stdout.readline(), 1)
            except asyncio.TimeoutError:
                raise AssertionError("Reused connected IMS bearer did not republish its unchanged address") from None
            assert replay == b"ADDRESS 3 27 1 2001:db8::2\n", replay
            assert sum(r[0] == "connect" for r in requests) == 2, requests
        if kind == "reconnect_after_disconnect":
            await asyncio.wait_for(succeeded.wait(), 5)
            succeeded.clear()
            process.send_signal(signal.SIGUSR1)
            await asyncio.wait_for(succeeded.wait(), 5)
            assert sum(r[0] == "connect" for r in requests) == 2, requests
        if kind == "create_reply_lost":
            await asyncio.sleep(0.15)
        if kind in (
            "bearer_removed",
            "object_removed_unknown_method",
            "object_query_error",
        ):
            bearers.pop(OWNED)
            await properties_changed()
            await asyncio.sleep(0.1)
        if kind == "owner_gone":
            await asyncio.wait_for(asyncio.gather(*delayed), 3)
            owner.disconnect()
            await owner.wait_for_disconnect()
        if kind == "owner_changed":
            await owner.release_name(MM)
            await replacement.request_name(MM)
        if kind == "crash":
            process.kill()
        else:
            process.send_signal(signal.SIGTERM)
        output, error = await asyncio.wait_for(process.communicate(), 8)
        assert b"CRITICAL" not in error, error
        assert not handler_errors, handler_errors
        failures = (
            "disconnect_error",
            "delete_error",
            "crash",
            "create_reply_lost",
            "object_query_error",
            "unknown_method_present",
        )
        assert (process.returncode == 0) == (kind not in failures), (requests, error)
        assert (state / "unclean").exists() == (kind in failures), (requests, error)
        assert DATA in bearers and FOREIGN_IMS in bearers
        expected = (
            []
            if kind in ("no_modem", "crash", "owner_gone", "create_reply_lost")
            else ["disconnect"]
        )
        if expected and kind not in (
            "disconnect_error",
            "object_removed_unknown_method",
            "object_query_error",
            "unknown_method_present",
        ):
            expected.append("delete")
        if kind in ("object_removed_unknown_method", "delete_removed_unknown_method"):
            assert sum(r[0] == "inspect_owned" for r in requests) == 1, requests
        if kind == "reconnect_after_disconnect":
            expected.insert(0, "disconnect")
        assert [r[0] for r in requests if r[0] in ("disconnect", "delete")] == expected
        if kind == "create_in_flight":
            assert not any(r[0] == "connect" for r in requests), requests
    finally:
        if process.returncode is None:
            process.kill()
            await process.wait()
        await asyncio.wait_for(asyncio.gather(*delayed), 3)
        if kind != "owner_gone":
            owner.disconnect()
        replacement.disconnect()
        await owner.wait_for_disconnect()
        await replacement.wait_for_disconnect()


async def run(address, root):
    cases = (
        "publish_late",
        "publish_eps",
        "publish_removed",
        "publish_stop",
        "cached_address_reuse",
        "normal",
        "create_in_flight",
        "connect_in_flight",
        "slow_disconnect",
        "owner_changed",
        "owner_gone",
        "bearer_removed",
        "object_removed_unknown_method",
        "delete_removed_unknown_method",
        "unknown_method_present",
        "object_query_error",
        "create_reply_lost",
        "disconnect_error",
        "delete_error",
        "no_modem",
        "crash",
        "deferred_enabling",
        "deferred_disconnecting",
        "deferred_stop",
        "deferred_bearer_removed",
        "deferred_modem_removed",
        "deferred_owner_changed",
        "retry_cancelled",
        "retry_eps_update",
        "retry_eps_cancelled",
        "retry_disabled",
        "retry_stop",
        "retry_owner_changed",
        "permanent_error",
        "reconnect_after_disconnect",
    )
    for case in cases:
        state = root / case
        state.mkdir()
        await scenario(address, case, state)
        if (state / "unclean").exists():
            await scenario(address, "dirty_start", state)
        print(f"PASS {case}", flush=True)


with tempfile.TemporaryDirectory(
    prefix="81voltd-lifecycle-", dir=os.environ.get("TMPDIR", "/dev/shm")
) as directory:
    root = Path(directory)
    config = root / "bus.conf"
    config.write_text(
        "<busconfig><type>session</type><listen>unix:tmpdir="
        + escape(directory)
        + '</listen><auth>EXTERNAL</auth><policy context="default">'
        '<allow own="*"/><allow send_destination="*"/>'
        '<allow receive_sender="*"/></policy></busconfig>'
    )
    bus = subprocess.Popen(
        [
            "dbus-daemon",
            "--config-file=" + str(config),
            "--nofork",
            "--print-address=1",
        ],
        stdout=subprocess.PIPE,
        text=True,
    )
    try:
        address = bus.stdout.readline().strip()
        assert address.startswith("unix:"), "Private bus did not start"
        asyncio.run(run(address, root))
    finally:
        bus.terminate()
        bus.wait(timeout=5)

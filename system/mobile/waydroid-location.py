"""Format GeoClue locations as NMEA for the Waydroid GNSS HAL."""

import argparse
import asyncio
from datetime import datetime, timezone
import errno
import json
import math
import os
import signal
import socket
import subprocess
import sys

GEOCLUE = 'org.freedesktop.GeoClue2'
LOCATION_ENABLED = ('dconf', 'read', '/org/gnome/system/location/enabled')


def nmea_time(value):
    if not value or len(value) < 19 or value[10] != 'T' or value[19] != 'Z':
        raise ValueError('invalid timestamp')
    return value[11:19].replace(':', ''), value[8:10] + value[5:7] + value[2:4]


def nmea_coord(value, positive, negative, degrees):
    if type(value) not in (int, float) or not math.isfinite(value):
        raise ValueError('invalid coordinate')
    hemi = positive if value >= 0 else negative
    value = abs(value)
    deg = int(value)
    return f'{deg:0{degrees}d}{(value - deg) * 60:07.4f}', hemi


def nmea_sentence(body):
    check = 0
    for char in body:
        check ^= ord(char)
    return f'${body}*{check:02X}\r\n'


def nmea_position(latitude, longitude, altitude, speed, timestamp, accuracy=None,
                  bearing=None):
    hhmmss, ddmmyy = nmea_time(timestamp)
    lat, ns = nmea_coord(latitude, 'N', 'S', 2)
    lon, ew = nmea_coord(longitude, 'E', 'W', 3)
    speed = max(speed, 0)
    # Field 7 is the used-satellite count and field 8 HDOP. Leaving the count
    # out shifts altitude into HDOP, which Android turns into a huge accuracy.
    # Android's GNSS HAL treats HDOP as 5 m per unit when no GST is present.
    # Android treats an absent accuracy flag as an optimistic 1 m fix, so
    # default to a conservative 50 m HDOP when the source has no accuracy.
    hdop = f'{(accuracy if accuracy and accuracy > 0 else 50) / 5:.1f}'
    height = '' if altitude is None else f'{altitude:.1f}'
    # Course over ground is only meaningful when the source reports one.
    course = f'{bearing % 360:.2f}' if bearing is not None and bearing >= 0 else ''
    gga = f'GPGGA,{hhmmss},{lat},{ns},{lon},{ew},1,00,{hdop},{height},M,0.0,M,,'
    rmc = f'GPRMC,{hhmmss},A,{lat},{ns},{lon},{ew},{speed * 1.943844:.2f},{course},{ddmmyy},,,A'
    return nmea_sentence(gga) + nmea_sentence(rmc)


def geoclue_timestamp(value):
    """GeoClue's Timestamp is (seconds, microseconds) since the epoch."""
    if isinstance(value, (list, tuple)):
        if len(value) != 2 or any(type(v) is not int for v in value):
            raise ValueError('invalid timestamp')
        seconds, microseconds = value
        if seconds < 0 or not 0 <= microseconds < 1000000:
            raise ValueError('invalid timestamp')
        moment = datetime.fromtimestamp(seconds, timezone.utc)
        return moment.replace(microsecond=microseconds).strftime('%Y-%m-%dT%H:%M:%SZ')
    return str(value)


def location_fields(payload):
    try:
        values = json.loads(payload)
        latitude = float(values['Latitude'])
        longitude = float(values['Longitude'])
        altitude = values.get('Altitude')
        if altitude is not None:
            altitude = float(altitude)
            # GeoClue reserves the lowest double for an unknown altitude.
            if altitude == -sys.float_info.max or not math.isfinite(altitude):
                altitude = None
        speed = float(values.get('Speed', -1))
        timestamp = geoclue_timestamp(values['Timestamp'])
    except (KeyError, TypeError, ValueError, json.JSONDecodeError) as error:
        raise ValueError('malformed location') from error
    if not math.isfinite(latitude) or not -90 <= latitude <= 90 or \
       not math.isfinite(longitude) or not -180 <= longitude <= 180:
        raise ValueError('location out of range')
    return latitude, longitude, altitude, speed, timestamp


async def read_location(bus, path):
    """Read one GeoClue Location object; signals carry only its path."""
    obj = bus.get_proxy_object(GEOCLUE, path, await bus.introspect(GEOCLUE, path))
    iface = obj.get_interface('org.freedesktop.GeoClue2.Location')
    values = {
        'Latitude': await iface.get_latitude(),
        'Longitude': await iface.get_longitude(),
        'Altitude': await iface.get_altitude(),
        'Speed': await iface.get_speed(),
        'Heading': await iface.get_heading(),
        'Accuracy': await iface.get_accuracy(),
        'Timestamp': await iface.get_timestamp(),
    }
    latitude, longitude, altitude, speed, timestamp = location_fields(json.dumps(values))
    return nmea_position(latitude, longitude, altitude, speed, timestamp, values['Accuracy'],
                         values['Heading'])


def location_enabled():
    """Respect an unset key, but do not forward if the check itself fails."""
    try:
        result = subprocess.run(LOCATION_ENABLED, capture_output=True, text=True,
                                timeout=2, check=False)
    except (OSError, subprocess.SubprocessError):
        return False
    return result.returncode == 0 and result.stdout.strip() in ('', 'true')


def wait_for_location():
    """Sleep until the desktop allows GeoClue to start a client."""
    from gi.repository import Gio, GLib

    settings = Gio.Settings.new('org.gnome.system.location')
    loop = GLib.MainLoop()
    # Subscribe before reading so a toggle during startup also wakes the loop.
    handler = settings.connect('changed::enabled', lambda *_: loop.quit())
    try:
        while not settings.get_boolean('enabled'):
            loop.run()
    finally:
        settings.disconnect(handler)


# A hung GeoClue request must not outlive the service's stop deadline.
START_TIMEOUT = 10
STOP_TIMEOUT = 3
READ_TIMEOUT = 5
HEALTH_INTERVAL = 15
RETRY_MIN = 1
RETRY_MAX = 30


async def dbus_connect(name, path, bus=None):
    from dbus_next.aio import MessageBus
    from dbus_next.constants import BusType

    owned = bus is None
    if owned:
        bus = MessageBus(bus_type=BusType.SYSTEM)
    try:
        if owned:
            await bus.connect()
        obj = bus.get_proxy_object(name, path, await bus.introspect(name, path))
        return bus, obj
    except BaseException:
        if owned:
            bus.disconnect()
        raise


async def session(connector, timeout, clients, delivered):
    """One bus owner, one subscription and at most one outstanding fix read."""
    loop = asyncio.get_running_loop()
    updates = asyncio.Queue(maxsize=1)
    bus = iface = None
    subscribed = started = False

    def updated(_, path):
        # GeoClue discards old location objects. Keep only the newest pending one.
        if updates.full():
            updates.get_nowait()
        updates.put_nowait(path)

    try:
        async with asyncio.timeout(START_TIMEOUT):
            bus, manager = await connector(GEOCLUE, '/org/freedesktop/GeoClue2/Manager')
            manager = manager.get_interface(GEOCLUE + '.Manager')
            path = await manager.call_get_client()
            _, client = await connector(GEOCLUE, path, bus=bus)
            iface = client.get_interface(GEOCLUE + '.Client')
            await iface.set_desktop_id('org.mobilelinux.waydroid-location')
            await iface.set_requested_accuracy_level(8)  # EXACT, including satellite GPS
            iface.on_location_updated(updated)
            subscribed = True
            await iface.call_start()
            started = True

        print('GeoClue client started', file=sys.stderr, flush=True)
        deadline = loop.time() + timeout
        while (remaining := deadline - loop.time()) > 0:
            try:
                path = await asyncio.wait_for(updates.get(), min(remaining, HEALTH_INTERVAL))
            except TimeoutError:
                if loop.time() >= deadline:
                    break
                # Cold starts and tunnels can be silent. Check the actual client
                # before disturbing a working receiver that has no fix yet.
                if not await asyncio.wait_for(iface.get_active(), READ_TIMEOUT):
                    raise ConnectionError('inactive client')
                continue

            if not clients:
                continue
            try:
                line = await asyncio.wait_for(read_location(bus, path), READ_TIMEOUT)
            except (ValueError, OverflowError):
                # A malformed sample does not invalidate the subscription.
                continue
            if not location_enabled():
                continue
            for client in list(clients):
                try:
                    # A frozen Android reader must not block the bridge. The HAL
                    # reconnects on EOF, so discard any partially written stream.
                    client.sendall(line.encode())
                except OSError:
                    clients.remove(client)
                    client.close()
                else:
                    if not delivered.is_set():
                        print('GNSS update forwarded', file=sys.stderr, flush=True)
                        delivered.set()
    finally:
        if bus is not None:
            try:
                if subscribed:
                    iface.off_location_updated(updated)
                if started:
                    await asyncio.wait_for(iface.call_stop(), STOP_TIMEOUT)
            except Exception as error:
                # Do not turn a shutdown cancellation into a retry if Stop hangs.
                print(f'GeoClue cleanup failed ({type(error).__name__})',
                      file=sys.stderr, flush=True)
            finally:
                bus.disconnect()


async def forward(connector, timeout, clients):
    delay = RETRY_MIN
    while True:
        if not location_enabled():
            # On the next start the process waits in GLib for a settings change.
            # This also covers a switch-off during recovery.
            return
        delivered = asyncio.Event()
        try:
            await session(connector, timeout, clients, delivered)
        except Exception as error:
            # Do not put location objects or D-Bus error payloads in the journal.
            if delivered.is_set():
                delay = RETRY_MIN
            print(f'GeoClue client failed ({type(error).__name__}), retry in {delay}s',
                  file=sys.stderr, flush=True)
            await asyncio.sleep(delay)
            delay = min(RETRY_MAX, delay * 2)
        else:
            delay = RETRY_MIN
            print('renewing the GeoClue client', file=sys.stderr, flush=True)


async def serve(path, timeout, connector=dbus_connect, stop=None):
    stop = stop or asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, stop.set)

    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM | socket.SOCK_CLOEXEC)
    # A killed predecessor may leave its socket behind; the HAL reconnects.
    try:
        server.bind(path)
    except OSError as error:
        if error.errno != errno.EADDRINUSE:
            raise
        os.unlink(path)
        server.bind(path)
    os.chmod(path, 0o660)
    try:
        os.chown(path, -1, 1021)
    except PermissionError:
        pass
    server.listen(4)
    server.setblocking(False)
    clients = []

    async def accept():
        while True:
            client, _ = await loop.sock_accept(server)
            client.setblocking(False)
            if len(clients) >= 4:
                clients.pop(0).close()
            clients.append(client)

    tasks = [asyncio.create_task(accept()), asyncio.create_task(stop.wait()),
             asyncio.create_task(forward(connector, timeout, clients))]
    try:
        done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for task in done:
            task.result()
    finally:
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        for client in clients:
            client.close()
        server.close()
        os.unlink(path)
        for sig in (signal.SIGTERM, signal.SIGINT):
            loop.remove_signal_handler(sig)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--socket', required=True)
    parser.add_argument('--timeout', type=int, default=600)
    args = parser.parse_args()
    wait_for_location()
    asyncio.run(serve(args.socket, args.timeout))


if __name__ == '__main__':
    main()

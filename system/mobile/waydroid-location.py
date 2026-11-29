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
    """Read Phosh's location switch; a missing dconf or key means enabled."""
    try:
        result = subprocess.run(LOCATION_ENABLED, capture_output=True, text=True,
                                timeout=5, check=False)
    except (OSError, subprocess.SubprocessError):
        return True
    return result.stdout.strip() != 'false'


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


async def dbus_connect(name, path, bus=None):
    from dbus_next.aio import MessageBus
    from dbus_next.constants import BusType

    bus = bus or await MessageBus(bus_type=BusType.SYSTEM).connect()
    obj = bus.get_proxy_object(name, path, await bus.introspect(name, path))
    return bus, obj


async def serve(path, timeout, connector=dbus_connect, stop=None):
    queue = asyncio.Queue(maxsize=8)
    pending = set()
    stop = stop or asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, stop.set)

    bus, manager = await connector(GEOCLUE, '/org/freedesktop/GeoClue2/Manager')
    iface = None

    async def consume(path):
        try:
            line = await read_location(bus, path)
        except Exception as error:  # DBus errors and malformed locations
            print(f'rejecting GeoClue update: {error}', file=sys.stderr, flush=True)
            return
        if queue.full():
            queue.get_nowait()
        queue.put_nowait(line.encode())

    def updated(_, path):
        task = asyncio.create_task(consume(path))
        pending.add(task)
        task.add_done_callback(pending.discard)

    async def connect():
        """Get this UID's GeoClue client and start it."""
        nonlocal iface
        # GetClient reuses this UID's client and is the only manager call that
        # does not block when an older client still holds GeoClue.
        client_path = await asyncio.wait_for(
            manager.get_interface('org.freedesktop.GeoClue2.Manager').call_get_client(), 10)
        _, client = await connector(GEOCLUE, client_path, bus=bus)
        iface = client.get_interface('org.freedesktop.GeoClue2.Client')
        await iface.set_desktop_id('org.mobilelinux.waydroid-location')
        # 8 is EXACT: only the satellite source can satisfy it. Lower levels
        # let GeoClue skip GPS when a coarse source is available.
        await iface.set_requested_accuracy_level(8)
        iface.on_location_updated(updated)
        await iface.call_start()

    async def release():
        if iface is None:
            return
        try:
            await iface.call_stop()
        except Exception as error:  # The client may already be gone.
            print(f'releasing GeoClue client: {error}', file=sys.stderr, flush=True)

    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM | socket.SOCK_CLOEXEC)
    # A killed predecessor may leave its socket behind; the HAL reconnects,
    # so replacing it is safe and avoids a restart loop.
    try:
        server.bind(path)
    except OSError as error:
        if error.errno != errno.EADDRINUSE:
            raise
        os.unlink(path)
        server.bind(path)
    # Android's gps HAL runs as uid/gid 1021 and must read the socket; apps
    # cannot reach it because only the containing directory is mounted.
    os.chmod(path, 0o660)
    try:
        os.chown(path, -1, 1021)
    except PermissionError:
        pass
    server.listen(4)
    server.setblocking(False)
    clients = []
    try:
        await connect()
        deadline = loop.time() + timeout
        while not stop.is_set():
            if loop.time() >= deadline:
                # The client expires by design; reconnect rather than leave
                # Android with a silent, stale fix.
                print('renewing the GeoClue client', file=sys.stderr, flush=True)
                await release()
                await connect()
                deadline = loop.time() + timeout
            tasks = [asyncio.create_task(loop.sock_accept(server)),
                     asyncio.create_task(queue.get()),
                     asyncio.create_task(stop.wait())]
            done, waiting = await asyncio.wait(tasks, timeout=max(0.0, deadline - loop.time()),
                                              return_when=asyncio.FIRST_COMPLETED)
            for task in waiting:
                task.cancel()
            for task in done:
                if task is tasks[0]:
                    client_socket, _ = task.result()
                    clients.append(client_socket)
                elif task is tasks[1]:
                    line = task.result()
                    # The Phosh location switch is authoritative even for this
                    # system client: hold updates back instead of serving a
                    # stale fix while it is off.
                    if not location_enabled():
                        continue
                    for client_socket in clients[:]:
                        try:
                            client_socket.sendall(line)
                        except (BrokenPipeError, ConnectionResetError):
                            client_socket.close()
                            clients.remove(client_socket)
    finally:
        for client_socket in clients:
            client_socket.close()
        server.close()
        os.unlink(path)
        # A restarting GeoClue may never answer; shutdown must not hang.
        try:
            await asyncio.wait_for(release(), 5)
        except Exception as error:
            print(f'releasing GeoClue client: {error}', file=sys.stderr, flush=True)
        bus.disconnect()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--socket', required=True)
    parser.add_argument('--timeout', type=int, default=600)
    args = parser.parse_args()
    wait_for_location()
    asyncio.run(serve(args.socket, args.timeout))


if __name__ == '__main__':
    main()

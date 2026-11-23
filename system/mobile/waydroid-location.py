"""Format GeoClue locations as NMEA for the Waydroid GNSS HAL."""

import argparse
import asyncio
import json
import math
import os
import signal
import socket
import sys

GEOCLUE = 'org.freedesktop.GeoClue2'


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


def nmea_position(latitude, longitude, altitude, speed, timestamp):
    hhmmss, ddmmyy = nmea_time(timestamp)
    lat, ns = nmea_coord(latitude, 'N', 'S', 2)
    lon, ew = nmea_coord(longitude, 'E', 'W', 3)
    status = 'A' if speed >= 0 else 'V'
    gga = f'GPGGA,{hhmmss},{lat},{ns},{lon},{ew},1,1.0,{altitude:.1f},M,0.0,M,,'
    rmc = f'GPRMC,{hhmmss},{status},{lat},{ns},{lon},{ew},{max(speed, 0) * 1.943844:.2f},,{ddmmyy},,,A'
    return nmea_sentence(gga) + nmea_sentence(rmc)


def location_fields(payload):
    try:
        values = json.loads(payload)
        latitude = float(values['Latitude'])
        longitude = float(values['Longitude'])
        altitude = float(values.get('Altitude', 0))
        speed = float(values.get('Speed', -1))
        timestamp = str(values['Timestamp'])
    except (KeyError, TypeError, ValueError, json.JSONDecodeError) as error:
        raise ValueError('malformed location') from error
    if not math.isfinite(latitude) or not -90 <= latitude <= 90 or \
       not math.isfinite(longitude) or not -180 <= longitude <= 180:
        raise ValueError('location out of range')
    return latitude, longitude, altitude, speed, timestamp


async def dbus_connect(name, path, bus=None):
    from dbus_next.aio import MessageBus
    from dbus_next.constants import BusType

    bus = bus or await MessageBus(bus_type=BusType.SYSTEM).connect()
    obj = bus.get_proxy_object(name, path, await bus.introspect(name, path))
    return bus, obj


async def serve(path, timeout, connector=dbus_connect, stop=None):
    bus, manager = await connector(GEOCLUE, '/org/freedesktop/GeoClue2/Manager')
    # GetClient returns the caller's existing client, but blocks while a
    # previous client from another process still holds GeoClue. CreateClient
    # gives this bounded bridge its own object.
    # GetClient reuses this UID's client and is the only manager call that
    # does not block when an older client still holds GeoClue.
    client_path = await asyncio.wait_for(
        manager.get_interface('org.freedesktop.GeoClue2.Manager').call_get_client(), 10)
    _, client = await connector(GEOCLUE, client_path, bus=bus)
    iface = client.get_interface('org.freedesktop.GeoClue2.Client')
    await iface.set_desktop_id('org.mobilelinux.waydroid-location')
    # 8 is EXACT: only the satellite source can satisfy it. Lower levels let
    # GeoClue skip GPS when a coarse source is available.
    await iface.set_requested_accuracy_level(8)

    queue = asyncio.Queue(maxsize=8)

    def updated(_, payload):
        try:
            line = nmea_position(*location_fields(payload))
        except ValueError as error:
            print(f'rejecting GeoClue update: {error}', file=sys.stderr, flush=True)
            return
        if queue.full():
            queue.get_nowait()
        queue.put_nowait(line.encode())

    iface.on_location_updated(updated)
    stop = stop or asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, stop.set)

    server = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM | socket.SOCK_CLOEXEC)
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
        await iface.call_start()
        deadline = loop.time() + timeout
        while not stop.is_set() and loop.time() < deadline:
            tasks = [asyncio.create_task(loop.sock_accept(server)), asyncio.create_task(queue.get()),
                     asyncio.create_task(stop.wait())]
            done, pending = await asyncio.wait(tasks, timeout=max(0, deadline - loop.time()),
                                             return_when=asyncio.FIRST_COMPLETED)
            for task in pending:
                task.cancel()
            if not done:
                break
            for task in done:
                if task is tasks[0]:
                    client_socket, _ = task.result()
                    clients.append(client_socket)
                elif task is tasks[1]:
                    line = task.result()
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
        try:
            await iface.call_stop()
        finally:
            os.unlink(path)
            bus.disconnect()


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--socket', required=True)
    parser.add_argument('--timeout', type=int, default=600)
    args = parser.parse_args()
    asyncio.run(serve(args.socket, args.timeout))


if __name__ == '__main__':
    main()

#!/usr/bin/env python3
"""Behavioral tests for the host-to-Waydroid location bridge."""

import asyncio
import contextlib
import importlib.util
import json
import socket
import sys
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / 'waydroid-location.py'


def load():
    spec = importlib.util.spec_from_file_location('waydroid_location', SOURCE)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    module = load()

    line = module.nmea_position(48.1173, 11.5166667, 545.4, 10.0,
                               '2023-01-02T03:04:05Z', 10.0)
    gga, rmc = line.split('\r\n')[:2]
    fields = gga[1:gga.index('*')].split(',')
    assert fields[:10] == ['GPGGA', '030405', '4807.0380', 'N', '01131.0000', 'E',
                          '1', '00', '2.0', '545.4'], fields
    assert fields[10:12] == ['M', '0.0'], fields
    assert rmc == '$GPRMC,030405,A,4807.0380,N,01131.0000,E,19.44,,020123,,,A*54', rmc

    south_west = module.nmea_position(-33.8688, -70.6693, 0, -1,
                                     '2023-01-02T03:04:05Z')
    assert '3352.1280,S,07040.1580,W' in south_west, south_west
    assert '$GPRMC,030405,A,' in south_west, south_west

    # Unknown accuracy must not read as a perfect 1 m fix in Android, which
    # treats an absent accuracy flag optimistically. Use a conservative HDOP.
    unknown = module.nmea_position(0, 0, 0, -1, '2023-01-02T03:04:05Z')
    assert unknown.split('\r\n')[0].split(',')[8] == '10.0', unknown

    # GeoClue uses -DBL_MAX for an unknown altitude. Android applications
    # must receive a position without altitude when the source has none.
    position = {'Latitude': 0, 'Longitude': 0, 'Timestamp': [1672628645, 0]}
    for altitude in (-sys.float_info.max, None, float('nan'), float('inf'), -float('inf')):
        fields = module.location_fields(json.dumps(dict(position, Altitude=altitude)))
        gga = module.nmea_position(*fields).split('\r\n')[0].split(',')
        assert gga[9] == '', 'an unavailable altitude was encoded as a measurement'
    fields = module.location_fields(json.dumps(position))
    assert module.nmea_position(*fields).split('\r\n')[0].split(',')[9] == ''
    for altitude in (0, -23.5):
        gga = module.nmea_position(0, 0, altitude, -1, '2023-01-02T03:04:05Z')
        assert gga.split('\r\n')[0].split(',')[9] == f'{altitude:.1f}'

    # Course over ground goes in RMC field 8; an unknown heading stays empty.
    moving = module.nmea_position(0, 0, 0, 1.0, '2023-01-02T03:04:05Z', bearing=270.0)
    assert moving.split('\r\n')[1].split(',')[8] == '270.00', moving
    still = module.nmea_position(0, 0, 0, 1.0, '2023-01-02T03:04:05Z', bearing=-1.0)
    assert still.split('\r\n')[1].split(',')[8] == '', still

    # GeoClue's Timestamp is a (seconds, microseconds) struct, not a string.
    geoclue = ('{"Latitude": 38.8835824, "Longitude": -77.1141244, "Altitude": 91.6,'
               ' "Speed": -1, "Timestamp": [1795467900, 250000]}')
    assert module.location_fields(geoclue)[4] == '2026-11-23T21:05:00Z'
    for bad in ('{}', '{"Latitude": "nan", "Longitude": 0, "Timestamp": [0, 0]}',
                '{"Latitude": 91, "Longitude": 0, "Timestamp": [0, 0]}',
                '{"Latitude": 0, "Longitude": 0, "Timestamp": "yesterday"}',
                '{"Latitude": 0, "Longitude": 0, "Timestamp": [0, 2000000]}'):
        try:
            module.nmea_position(*module.location_fields(bad))
        except ValueError:
            pass
        else:
            raise AssertionError(f'accepted malformed location {bad}')

    # The switch reader treats only an explicit "false" as off, so a missing
    # dconf or key keeps location working.
    class Result:
        def __init__(self, stdout):
            self.stdout = stdout

    for output, expected in (('true\n', True), ('false\n', False), ('', True)):
        module.subprocess.run = lambda *args, output=output, **kwargs: Result(output)
        assert module.location_enabled() is expected, output

    asyncio.run(serves_one_client(module))
    asyncio.run(renews_client(module))
    print('PASS: NMEA formatting covers both hemispheres, movement state and malformed updates; '
          'the bridge serves a bounded socket between GeoClue start and stop')


async def serves_one_client(module):
    class Manager:
        async def call_get_client(self):
            return '/client'

    class Client:
        def __init__(self):
            self.updated = None
            self.started = self.stopped = False

        def on_location_updated(self, callback):
            self.updated = callback

        async def set_desktop_id(self, value):
            assert value == 'org.mobilelinux.waydroid-location'

        async def set_requested_accuracy_level(self, value):
            assert value == 8

        async def call_start(self):
            self.started = True
            self.starts = getattr(self, 'starts', 0) + 1

        async def call_stop(self):
            self.stopped = True
            self.stops = getattr(self, 'stops', 0) + 1

    class Location:
        # Each GeoClue update has its own longitude so a dropped update is
        # distinguishable from a delivered one.
        longitudes = iter([11.5166667, 12.0])

        async def get_latitude(self):
            return 48.1173

        async def get_longitude(self):
            return next(Location.longitudes)

        async def get_altitude(self):
            return 545.4

        async def get_speed(self):
            return 10.0

        async def get_heading(self):
            # Unknown heading is -1 in GeoClue.
            return -1.0

        async def get_accuracy(self):
            return 10.0

        async def get_timestamp(self):
            # 2023-01-02T03:04:05Z
            return [1672628645, 0]

    class Object:
        def __init__(self, value):
            self.value = value

        def get_interface(self, name):
            return self.value

    client = Client()
    buses = []

    async def connector(name, path, bus=None):
        assert name == 'org.freedesktop.GeoClue2'
        assert not bus or path in ('/client', '/location')
        new = bus or Bus()
        if new not in buses:
            buses.append(new)
        value = Manager() if path == '/org/freedesktop/GeoClue2/Manager' else \
            client if path == '/client' else Location()
        return new, Object(value)

    class Bus:
        disconnected = False

        def disconnect(self):
            self.disconnected = True

        async def introspect(self, name, path):
            assert name == 'org.freedesktop.GeoClue2' and path == '/location'
            return None

        def get_proxy_object(self, name, path, introspection):
            assert name == 'org.freedesktop.GeoClue2' and path == '/location'
            return Object(Location())

    with tempfile.TemporaryDirectory() as directory:
        path = directory + '/nmea.sock'
        # A predecessor killed before cleanup leaves its socket behind.
        stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        stale.bind(path)
        stale.close()
        stop = asyncio.Event()
        task = asyncio.create_task(module.serve(path, 5, connector=connector, stop=stop))
        while not Path(path).exists() or Path(path).stat().st_mode & 0o777 != 0o660:
            await asyncio.sleep(0.01)
        reader, writer = await asyncio.open_unix_connection(path)
        enabled = [False]
        original = module.location_enabled
        module.location_enabled = lambda: enabled[0]
        try:
            # The Phosh switch is off: a GeoClue update reaches the bridge but
            # is not written to Android.
            client.updated(None, '/location')
            with contextlib.suppress(asyncio.TimeoutError):
                await asyncio.wait_for(reader.readuntil(b'\r\n'), 0.3)
                raise AssertionError('location delivered while the switch is off')
            enabled[0] = True
            client.updated(None, '/location')
            line = await asyncio.wait_for(reader.readuntil(b'\r\n'), 5)
            assert line.startswith(b'$GPGGA,030405,4807.0380,N,01200.0000,E'), line
            line = await asyncio.wait_for(reader.readuntil(b'\r\n'), 5)
            assert line.startswith(b'$GPRMC,030405,A,'), line
            assert not task.done()
            stop.set()
            await asyncio.wait_for(task, 1)
        finally:
            module.location_enabled = original
        writer.close()
        await writer.wait_closed()
    assert client.started and client.stopped, (client.started, client.stopped)
    assert buses and all(bus.disconnected for bus in buses), [bus.disconnected for bus in buses]


async def renews_client(module):
    """A client that outlives its timeout is replaced, not abandoned."""
    class Manager:
        async def call_get_client(self):
            return '/client'

    class Client:
        starts = stops = 0

        def on_location_updated(self, callback):
            pass

        async def set_desktop_id(self, value):
            pass

        async def set_requested_accuracy_level(self, value):
            pass

        async def call_start(self):
            Client.starts += 1

        async def call_stop(self):
            Client.stops += 1

    class Object:
        def __init__(self, value):
            self.value = value

        def get_interface(self, name):
            return self.value

    class Bus:
        def disconnect(self):
            pass

    async def connector(name, path, bus=None):
        new = bus or Bus()
        value = Manager() if path == '/org/freedesktop/GeoClue2/Manager' else Client()
        return new, Object(value)

    with tempfile.TemporaryDirectory() as directory:
        path = directory + '/nmea.sock'
        stop = asyncio.Event()
        task = asyncio.create_task(module.serve(path, 1, connector=connector, stop=stop))
        for _ in range(200):
            if Client.starts >= 2:
                break
            await asyncio.sleep(0.05)
        assert Client.starts >= 2, 'the bridge did not renew its client'
        assert not task.done(), 'the bridge exited instead of renewing its client'
        stop.set()
        await asyncio.wait_for(task, 5)
    assert Client.starts >= 2 and Client.stops >= 1, (Client.starts, Client.stops)


if __name__ == '__main__':
    sys.exit(main())

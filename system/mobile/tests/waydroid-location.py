#!/usr/bin/env python3
"""Behavioral tests for the host-to-Waydroid location bridge."""

import importlib.util
import asyncio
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
                               '2023-01-02T03:04:05Z')
    assert line == (
        '$GPGGA,030405,4807.0380,N,01131.0000,E,1,1.0,545.4,M,0.0,M,,*5F\r\n'
        '$GPRMC,030405,A,4807.0380,N,01131.0000,E,19.44,,020123,,,A*54\r\n'), line

    south_west = module.nmea_position(-33.8688, -70.6693, 0, -1,
                                     '2023-01-02T03:04:05Z')
    assert '3352.1280,S,07040.1580,W' in south_west, south_west
    assert '$GPRMC,030405,V,' in south_west, south_west

    for bad in ('{}', '{"Latitude": "nan", "Longitude": 0, "Timestamp": "2023-01-02T03:04:05Z"}',
                '{"Latitude": 91, "Longitude": 0, "Timestamp": "2023-01-02T03:04:05Z"}',
                '{"Latitude": 0, "Longitude": 0, "Timestamp": "yesterday"}'):
        try:
            module.nmea_position(*module.location_fields(bad))
        except ValueError:
            pass
        else:
            raise AssertionError(f'accepted malformed location {bad}')

    asyncio.run(serves_one_client(module))
    print('PASS: NMEA formatting covers both hemispheres, movement state and malformed updates; '
          'the bridge serves a bounded socket between GeoClue start and stop')


async def serves_one_client(module):
    class Manager:
        async def call_create_client(self):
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
            assert value == 1

        async def call_start(self):
            self.started = True

        async def call_stop(self):
            self.stopped = True

    class Object:
        def __init__(self, value):
            self.value = value

        def get_interface(self, name):
            return self.value

    client = Client()
    buses = []

    async def connector(name, path, bus=None):
        assert name == 'org.freedesktop.GeoClue2'
        assert not bus or path == '/client'
        new = bus or Bus()
        if new not in buses:
            buses.append(new)
        return new, Object(Manager() if path == '/org/freedesktop/GeoClue2/Manager' else client)

    class Bus:
        disconnected = False

        def disconnect(self):
            self.disconnected = True

    with tempfile.TemporaryDirectory() as directory:
        path = directory + '/nmea.sock'
        stop = asyncio.Event()
        task = asyncio.create_task(module.serve(path, 5, connector=connector, stop=stop))
        while not Path(path).exists():
            await asyncio.sleep(0.01)
        assert Path(path).stat().st_mode & 0o777 == 0o660
        reader, writer = await asyncio.open_unix_connection(path)
        client.updated(None, 'not json')
        client.updated(None, json.dumps({
            'Latitude': 48.1173, 'Longitude': 11.5166667, 'Altitude': 545.4,
            'Speed': 10.0, 'Timestamp': '2023-01-02T03:04:05Z'}))
        line = await asyncio.wait_for(reader.readuntil(b'\r\n'), 1)
        assert line.startswith(b'$GPGGA,030405,4807.0380,N,01131.0000,E'), line
        line = await asyncio.wait_for(reader.readuntil(b'\r\n'), 1)
        assert line.startswith(b'$GPRMC,030405,A,'), line
        assert not task.done()
        stop.set()
        await asyncio.wait_for(task, 1)
        writer.close()
        await writer.wait_closed()
    assert client.started and client.stopped, (client.started, client.stopped)
    assert buses and all(bus.disconnected for bus in buses), [bus.disconnected for bus in buses]


if __name__ == '__main__':
    sys.exit(main())

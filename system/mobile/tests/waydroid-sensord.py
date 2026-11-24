#!/usr/bin/env python3
"""Behavioral tests for the host sensor daemon."""

import asyncio
import importlib.machinery
import importlib.util
import json
import socket
import tempfile
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[1] / 'sensors' / 'waydroid-sensord'


def load():
    spec = importlib.util.spec_from_loader('sensord', importlib.machinery.SourceFileLoader('sensord', str(SOURCE)))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def main():
    module = load()

    async def run():
        seen = []

        async def connector(path, interface, properties):
            seen.append((path, interface, properties))
            return {'CompassHeading': 123.5}

        with tempfile.TemporaryDirectory() as directory:
            # Unix socket paths are limited to ~107 bytes.
            path = directory + '/s.sock'
            stale = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
            stale.bind(path)
            stale.close()
            stop = asyncio.Event()
            task = asyncio.create_task(module.serve(path, connector=connector, stop=stop))
            while True:
                try:
                    reader, writer = await asyncio.open_unix_connection(path)
                    break
                except (ConnectionRefusedError, FileNotFoundError):
                    await asyncio.sleep(0.01)
            line = await asyncio.wait_for(reader.readline(), 5)
            assert json.loads(line) == {'compassHeading': 123.5}, line
            mode = Path(path).stat().st_mode & 0o777
            assert mode == 0o660, oct(mode)
            writer.close()
            await writer.wait_closed()
            stop.set()
            await asyncio.wait_for(task, 5)
            assert not Path(path).exists()
        assert seen == [('/net/hadess/SensorProxy/Compass', 'net.hadess.SensorProxy.Compass',
                         ['CompassHeading'])], seen

    asyncio.run(run())
    print('PASS: the daemon serves the host compass on a private socket and cleans up')


if __name__ == '__main__':
    main()

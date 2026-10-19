import asyncio
import json
import sys
from pathlib import Path
from dbus_next import Message, MessageType
from dbus_next.aio import MessageBus

PYTHON = sys.executable
PROGRAM = str(Path(__file__).with_name('bridge.py'))
NAME = 'org.mpris.MediaPlayer2.waydroid'
PATH = '/org/mpris/MediaPlayer2'


async def main():
    p = await asyncio.create_subprocess_exec(PYTHON, PROGRAM, stdin=asyncio.subprocess.PIPE,
                                             stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.PIPE)
    bus = await MessageBus().connect()
    async def owns():
        reply = await bus.call(Message(destination='org.freedesktop.DBus', path='/org/freedesktop/DBus',
              interface='org.freedesktop.DBus', member='NameHasOwner', signature='s', body=[NAME]))
        return reply.body[0]
    async def wait_owner(value):
        for _ in range(50):
            if await owns() == value:
                return
            await asyncio.sleep(.05)
        raise AssertionError('MPRIS lifecycle did not reach expected owner state')
    async def update(frame):
        p.stdin.write(json.dumps(frame).encode() + b'\n')
        await p.stdin.drain()
    try:
        value = {'id': 'a' * 32 + '_s1', 'label': 'Test player', 'state': 3, 'actions': 4 | 2 | 16 | 32,
                 'title': 'Test title', 'artist': 'Test artist', 'duration': 100000, 'position': 0, 'updated': 0, 'speed': 1}
        await update({'sessions': [value]})
        await wait_owner(True)
        reply = await bus.call(Message(destination=NAME, path=PATH, interface='org.freedesktop.DBus.Properties',
                                       member='GetAll', signature='s', body=['org.mpris.MediaPlayer2.Player']))
        assert reply.message_type == MessageType.METHOD_RETURN, reply.error_name
        assert reply.body[0]['PlaybackStatus'].value == 'Playing'
        assert reply.body[0]['Metadata'].value['xesam:title'].value == 'Test title'
        assert reply.body[0]['CanGoNext'].value is True
        reply = await bus.call(Message(destination=NAME, path=PATH, interface='org.mpris.MediaPlayer2.Player', member='Pause'))
        assert reply.message_type == MessageType.METHOD_RETURN
        command = json.loads(await asyncio.wait_for(p.stdout.readline(), 2))
        assert command == {'id': value['id'], 'command': 'pause'}
        await update({'sessions': []})
        await wait_owner(False)
        p.stdin.close()
        await asyncio.wait_for(p.wait(), 3)
        assert p.returncode == 0, (await p.stderr.read()).decode()
        print('Private-bus metadata, transport and session-removal checks passed')
    finally:
        bus.disconnect()
        if p.returncode is None:
            p.kill()
            await p.wait()


asyncio.run(main())

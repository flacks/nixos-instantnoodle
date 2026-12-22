import asyncio
import base64
import os
import tempfile
from urllib.parse import urlsplit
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
    runtime = tempfile.TemporaryDirectory()
    p = await asyncio.create_subprocess_exec(PYTHON, PROGRAM, env=dict(os.environ, XDG_RUNTIME_DIR=runtime.name),
                                             stdin=asyncio.subprocess.PIPE,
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
    async def metadata_with_art(expected):
        for _ in range(50):
            reply = await bus.call(Message(destination=NAME, path=PATH, interface='org.freedesktop.DBus.Properties',
                                           member='Get', signature='ss', body=['org.mpris.MediaPlayer2.Player', 'Metadata']))
            metadata = reply.body[0].value
            if expected is not None and metadata.get('mpris:artUrl') and metadata['mpris:artUrl'].value != expected:
                return metadata
            if expected is None and 'mpris:artUrl' not in metadata:
                return metadata
            await asyncio.sleep(.02)
        raise AssertionError('Artwork did not change')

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
        initial = reply.body[0]['Metadata'].value
        assert 'mpris:artUrl' not in initial
        track = initial['mpris:trackid'].value
        prev = None
        for marker in [b'first', b'second']:
            image = b'\xff\xd8\xff' + marker + b'\xff\xd9'
            value['art'] = base64.b64encode(image).decode()
            await update({'sessions': [value]})
            meta = await metadata_with_art(prev.as_uri() if prev else '')
            assert meta['mpris:trackid'].value == track
            uri = urlsplit(meta['mpris:artUrl'].value)
            assert uri.scheme == 'file' and not uri.netloc
            path = Path(uri.path)
            assert path.parent.parent == Path(runtime.name)
            assert path.parent.stat().st_mode & 0o077 == 0
            assert path.stat().st_mode & 0o077 == 0
            assert path.read_bytes() == image
            assert prev is None or not prev.exists()
            prev = path
        with_art = value.copy()
        del value['art']
        await update({'sessions': [value]})
        assert 'mpris:artUrl' not in await metadata_with_art(None)
        assert not path.exists()
        await update({'sessions': [with_art]})
        await metadata_with_art('')
        reply = await bus.call(Message(destination=NAME, path=PATH, interface='org.mpris.MediaPlayer2.Player', member='Pause'))
        assert reply.message_type == MessageType.METHOD_RETURN
        command = json.loads(await asyncio.wait_for(p.stdout.readline(), 2))
        assert command == {'id': value['id'], 'command': 'pause'}
        # A second player snapshot can add seeking without changing tracks.
        iface = 'org.mpris.MediaPlayer2.Player'
        async def call(member, signature, *args):
            reply = await bus.call(Message(destination=NAME, path=PATH, interface=iface,
                                           member=member, signature=signature, body=list(args)))
            assert reply.message_type == MessageType.METHOD_RETURN, reply.error_name
        async def prop(key):
            reply = await bus.call(Message(destination=NAME, path=PATH,
                interface='org.freedesktop.DBus.Properties', member='Get',
                signature='ss', body=[iface, key]))
            return reply.body[0].value

        assert not await prop('CanSeek')
        await call('Seek', 'x', 30000000)
        value.update(state=2, position=20000, actions=value['actions'] | 256)
        await update({'sessions': [value]})
        await metadata_with_art(None)
        assert await prop('CanSeek')
        async def check_jump(member, args, ms):
            pending = asyncio.create_task(call(member, 'x' if member == 'Seek' else 'ox', *args))
            result = json.loads(await asyncio.wait_for(p.stdout.readline(), 2))
            assert result == dict(id=value['id'], command='seek', position=ms), result
            # An old Android snapshot may arrive before the seek callback.
            await update({'sessions': [value]})
            value['position'] = ms
            await update({'sessions': [value]})
            await asyncio.wait_for(pending, 2)
            assert await prop('Position') == ms * 1000
        await check_jump('Seek', [30000000], 50000)
        await check_jump('Seek', [-10000000], 40000)
        await check_jump('Seek', [-60000000], 0)
        await call('SetPosition', 'ox', '/stale', 7000000)
        await call('SetPosition', 'ox', track, -1)
        await call('SetPosition', 'ox', track, 100000001)
        await check_jump('SetPosition', [track, 90000000], 90000)
        await call('Seek', 'x', 30000000)
        assert json.loads(await asyncio.wait_for(p.stdout.readline(), 2)) == dict(id=value['id'], command='next')
        await update({'sessions': []})
        await wait_owner(False)
        assert not list(Path(runtime.name).iterdir())
        # Restarting the service while music plays also removes its cover.
        await update({'sessions': [with_art]})
        await wait_owner(True)
        await metadata_with_art('')
        p.terminate()
        await asyncio.wait_for(p.wait(), 3)
        assert p.returncode == 0, (await p.stderr.read()).decode()
        assert not list(Path(runtime.name).iterdir())
        print('Private-bus metadata, transport and session-removal checks passed')
    finally:
        bus.disconnect()
        if p.returncode is None:
            p.kill()
            await p.wait()
        runtime.cleanup()


asyncio.run(main())

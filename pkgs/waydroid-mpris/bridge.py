"""Android MediaSession to session-bus MPRIS, without playback polling."""
import asyncio
import base64
import binascii
import hashlib
import json
import math
import os
from pathlib import Path
import re
import signal
import sys
import tempfile
import time

ID = re.compile(r'[a-f0-9]{32}_s[1-9][0-9]{0,5}')
ACTION_SEEK_TO = 1 << 8
MAX_MEDIA_MS = 31536000000
PLAYING = {3, 4, 5, 6, 8, 9, 10, 11}


def encode_snapshot(values):
    line = json.dumps({'sessions': values}, ensure_ascii=False, separators=(',', ':')).encode() + b'\n'
    if len(line) >= 65536:
        raise ValueError('Media frame exceeds wire limit')
    return line


def validate(frame):
    if not isinstance(frame, dict) or not isinstance(frame.get('sessions'), list) or len(frame['sessions']) > 16:
        raise ValueError('Invalid session frame')
    result = []
    seen = set()
    for raw in frame['sessions']:
        if not isinstance(raw, dict) or not isinstance(raw.get('id'), str) or not ID.fullmatch(raw['id']) or raw['id'] in seen:
            raise ValueError('Invalid session identity')
        value = {'id': raw['id']}
        seen.add(raw['id'])
        for key in ['label', 'package', 'title', 'artist', 'album']:
            text = raw.get(key, '')
            if not isinstance(text, str) or len(text) > 512:
                raise ValueError('Invalid media text')
            value[key] = text.replace('\0', '').encode('utf-8', 'replace').decode('utf-8')
        for key, maximum in [('state', 11), ('actions', 2**63-1), ('duration', MAX_MEDIA_MS), ('position', MAX_MEDIA_MS), ('updated', 2**53-1)]:
            number = raw.get(key, 0)
            if type(number) is not int or not 0 <= number <= maximum:
                raise ValueError('Invalid media value')
            value[key] = number
        speed = raw.get('speed', 1.0)
        if type(speed) not in (int, float) or not math.isfinite(speed) or not 0 <= speed <= 16:
            raise ValueError('Invalid playback rate')
        value['speed'] = speed
        art = raw.get('art')
        if isinstance(art, str) and 0 < len(art) <= 24000:
            try:
                jpeg = base64.b64decode(art, validate=True)
            except (ValueError, binascii.Error):
                pass
            else:
                if jpeg.startswith(b'\xff\xd8\xff') and jpeg.endswith(b'\xff\xd9'):
                    value['art'] = art
        result.append(value)
    return result


class Artwork:
    """The desktop publisher owns one private, replaceable thumbnail."""
    def __init__(self):
        self.directory = None
        self.path = None

    def clear(self):
        if self.directory is not None:
            self.directory.cleanup()
            self.directory = None
            self.path = None

    def update(self, value):
        art = value.get('art') if value else None
        if not art:
            self.clear()
            return None
        try:
            if self.directory is None:
                self.directory = tempfile.TemporaryDirectory(
                    dir=os.environ['XDG_RUNTIME_DIR'], prefix='waydroid-mpris-', ignore_cleanup_errors=True)
            jpeg = base64.b64decode(art, validate=True)
            path = Path(self.directory.name) / (hashlib.sha256(jpeg).hexdigest() + '.jpg')
            if path != self.path:
                fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
                with os.fdopen(fd, 'wb') as image:
                    image.write(jpeg)
                if self.path:
                    self.path.unlink(missing_ok=True)
                self.path = path
            return path.as_uri()
        except (KeyError, OSError, ValueError):
            self.clear()
            return None


def position_us(value, now_ms=None):
    position = value['position'] * 1000
    if value['state'] == 3 and value['updated']:
        if now_ms is None:
            now_ms = time.clock_gettime(time.CLOCK_BOOTTIME) * 1000
        position += int(max(0, now_ms - value['updated']) * value['speed'] * 1000)
    return min(position, (value['duration'] or MAX_MEDIA_MS) * 1000)


def track_id(value):
    identity = json.dumps([value.get(k) for k in ['id', 'title', 'artist', 'album', 'duration']], ensure_ascii=True)
    return '/org/mpris/MediaPlayer2/track/' + hashlib.sha256(identity.encode()).hexdigest()


class Sessions:
    def __init__(self):
        self.selected = None
        self.art_url = None

    def update(self, frame):
        values = validate(frame)
        self.selected = next((value for value in values if value['state'] in PLAYING),
                             values[0] if values else None)

    def command(self, command):
        if self.selected is None:
            return None
        required = {'play': 4 | 512, 'pause': 2 | 512, 'stop': 1,
                    'next': 32, 'previous': 16,
                    'playpause': 512 | (2 if self.selected['state'] in PLAYING else 4)}
        if command not in required or not self.selected['actions'] & required[command]:
            return None
        return {'id': self.selected['id'], 'command': command}


def interfaces(sessions, send):
    from dbus_next import Variant, DBusError
    from dbus_next.constants import PropertyAccess
    from dbus_next.service import ServiceInterface, method, dbus_property, signal as dbus_signal

    def current():
        return sessions.selected or {}

    def invoke(command):
        value = sessions.command(command)
        if value:
            send(value)

    class Root(ServiceInterface):
        def __init__(self):
            super().__init__('org.mpris.MediaPlayer2')

        @method()
        def Raise(self):
            pass

        @method()
        def Quit(self):
            pass

        @dbus_property(access=PropertyAccess.READ)
        def CanQuit(self) -> 'b':
            return False

        @dbus_property(access=PropertyAccess.READ)
        def CanRaise(self) -> 'b':
            return False

        @dbus_property(access=PropertyAccess.READ)
        def HasTrackList(self) -> 'b':
            return False

        @dbus_property(access=PropertyAccess.READ)
        def Identity(self) -> 's':
            return current().get('label') or 'Android media'

        @dbus_property(access=PropertyAccess.READ)
        def DesktopEntry(self) -> 's':
            package = current().get('package', '')
            return 'waydroid.' + package if re.fullmatch(r'[A-Za-z0-9_.]+', package) else 'Waydroid'

        @dbus_property(access=PropertyAccess.READ)
        def SupportedUriSchemes(self) -> 'as':
            return []

        @dbus_property(access=PropertyAccess.READ)
        def SupportedMimeTypes(self) -> 'as':
            return []

    class Player(ServiceInterface):
        def __init__(self):
            super().__init__('org.mpris.MediaPlayer2.Player')
            self.seek_lock = asyncio.Lock()
            self.seek_done = asyncio.Event()
            self.target_us = None

        @method()
        def Next(self):
            invoke('next')

        @method()
        def Previous(self):
            invoke('previous')

        @method()
        def Pause(self):
            invoke('pause')

        @method()
        def PlayPause(self):
            invoke('playpause')

        @method()
        def Stop(self):
            invoke('stop')

        @method()
        def Play(self):
            invoke('play')

        @dbus_signal()
        def Seeked(self, position) -> 'x':
            return position

        def on_snapshot(self, previous):
            value = sessions.selected
            if not value or not previous or track_id(previous) != track_id(value):
                self.seek_done.set()
                return
            now = time.clock_gettime(time.CLOCK_BOOTTIME) * 1000
            position = position_us(value, now)
            jump = abs(position - position_us(previous, now))
            landed = self.target_us is not None and abs(position - self.target_us) <= 250000
            if jump > 750000 or (landed and jump > 0):
                self.Seeked(position)
                self.seek_done.set()

        async def seek(self, track, amount, relative):
            # Serialize rapid taps. Phosh reads Position immediately after
            # the method returns, including when its progress timer is off.
            async with self.seek_lock:
                value = sessions.selected
                if not self.CanSeek or track_id(value) != track:
                    return
                position = self.Position
                target = max(0, position + amount) if relative else amount
                if value['duration'] and target > value['duration'] * 1000:
                    if relative:
                        invoke('next')
                    return
                if not 0 <= target <= MAX_MEDIA_MS * 1000 or target // 1000 == position // 1000:
                    return
                self.seek_done.clear()
                self.target_us = target
                try:
                    send({'id': value['id'], 'command': 'seek', 'position': target // 1000})
                    await asyncio.wait_for(self.seek_done.wait(), 1)
                except asyncio.TimeoutError:
                    pass  # Only Android can confirm a position change.
                finally:
                    self.target_us = None

        @method()
        async def Seek(self, offset: 'x'):
            if self.CanSeek:
                await self.seek(track_id(current()), offset, True)

        @method()
        async def SetPosition(self, track: 'o', position: 'x'):
            await self.seek(track, position, False)

        @method()
        def OpenUri(self, uri: 's'):
            raise DBusError('org.freedesktop.DBus.Error.NotSupported', 'Open the Android app to choose media')

        @dbus_property(access=PropertyAccess.READ)
        def PlaybackStatus(self) -> 's':
            state = current().get('state', 0)
            return 'Playing' if state in PLAYING else 'Paused' if state == 2 else 'Stopped'

        @dbus_property(access=PropertyAccess.READWRITE)
        def Rate(self) -> 'd':
            return 1.0

        @Rate.setter
        def Rate(self, value: 'd'):
            if value != 1.0:
                raise DBusError('org.freedesktop.DBus.Error.NotSupported', 'Playback rate is controlled by the Android app')

        @dbus_property(access=PropertyAccess.READ)
        def Metadata(self) -> 'a{sv}':
            value = current()
            if not value:
                return {}
            data = {'mpris:trackid': Variant('o', track_id(value)),
                    'xesam:title': Variant('s', value['title'] or self_root.Identity)}
            if sessions.art_url:
                data['mpris:artUrl'] = Variant('s', sessions.art_url)
            if value['artist']:
                data['xesam:artist'] = Variant('as', [value['artist']])
            if value['album']:
                data['xesam:album'] = Variant('s', value['album'])
            if value['duration']:
                data['mpris:length'] = Variant('x', value['duration'] * 1000)
            return data

        @dbus_property(access=PropertyAccess.READWRITE)
        def Volume(self) -> 'd':
            return 1.0

        @Volume.setter
        def Volume(self, value: 'd'):
            if value != 1.0:
                raise DBusError('org.freedesktop.DBus.Error.NotSupported', 'Use the system volume controls')

        @dbus_property(access=PropertyAccess.READ)
        def Position(self) -> 'x':
            value = current()
            if not value:
                return 0
            return position_us(value)

        @dbus_property(access=PropertyAccess.READ)
        def MinimumRate(self) -> 'd':
            return 1.0

        @dbus_property(access=PropertyAccess.READ)
        def MaximumRate(self) -> 'd':
            return 1.0

        @dbus_property(access=PropertyAccess.READ)
        def CanGoNext(self) -> 'b':
            return sessions.command('next') is not None

        @dbus_property(access=PropertyAccess.READ)
        def CanGoPrevious(self) -> 'b':
            return sessions.command('previous') is not None

        @dbus_property(access=PropertyAccess.READ)
        def CanPlay(self) -> 'b':
            return sessions.command('play') is not None

        @dbus_property(access=PropertyAccess.READ)
        def CanPause(self) -> 'b':
            return sessions.command('pause') is not None

        @dbus_property(access=PropertyAccess.READ)
        def CanSeek(self) -> 'b':
            return bool(current().get('actions', 0) & ACTION_SEEK_TO)

        @dbus_property(access=PropertyAccess.READ)
        def CanControl(self) -> 'b':
            return self.CanSeek or any(sessions.command(command) is not None for command in ['play', 'pause', 'next', 'previous', 'stop', 'playpause'])

    self_root = Root()
    return self_root, Player()


async def publish():
    from dbus_next.aio import MessageBus
    from dbus_next.constants import NameFlag, RequestNameReply

    reader = asyncio.StreamReader(limit=65536)
    loop = asyncio.get_running_loop()
    await loop.connect_read_pipe(lambda: asyncio.StreamReaderProtocol(reader), sys.stdin.buffer)
    sessions = Sessions()
    artwork = Artwork()
    bus = None
    root = player = None
    old_root = old_player = None
    send = lambda value: print(json.dumps(value, separators=(',', ':')), flush=True)
    loop.add_signal_handler(signal.SIGTERM, asyncio.current_task().cancel)
    try:
        while line := await reader.readline():
            previous = sessions.selected
            sessions.update(json.loads(line))
            if bus:
                player.on_snapshot(previous)
            sessions.art_url = artwork.update(sessions.selected)
            if sessions.selected is None:
                if bus:
                    bus.disconnect()
                    bus = None
                old_root = old_player = None
                continue
            if bus is None:
                bus = await MessageBus().connect()
                root, player = interfaces(sessions, send)
                bus.export('/org/mpris/MediaPlayer2', root)
                bus.export('/org/mpris/MediaPlayer2', player)
                result = await bus.request_name('org.mpris.MediaPlayer2.waydroid', NameFlag.DO_NOT_QUEUE)
                if result != RequestNameReply.PRIMARY_OWNER:
                    raise RuntimeError('Another Android media bridge owns the player name')
            root_values = {'Identity': root.Identity, 'DesktopEntry': root.DesktopEntry}
            player_values = {key: getattr(player, key) for key in ['PlaybackStatus', 'Metadata', 'CanGoNext', 'CanGoPrevious', 'CanPlay', 'CanPause', 'CanSeek', 'CanControl']}
            # Position advances from the existing timestamp; no progress timer.
            if root_values != old_root:
                root.emit_properties_changed(root_values)
                old_root = root_values
            if player_values != old_player:
                player.emit_properties_changed(player_values)
                old_player = player_values
    except asyncio.CancelledError:
        pass
    finally:
        loop.remove_signal_handler(signal.SIGTERM)
        artwork.clear()
        if bus:
            bus.disconnect()


if __name__ == '__main__':
    asyncio.run(publish())

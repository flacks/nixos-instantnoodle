"""Follow Phosh display power and visibility, leaving background services running.

The unprivileged child observes display power and a fixed visibility state. The root
parent accepts a fixed set of states and sends idempotent Android sleep/wake keys.
It never starts, thaws, freezes or stops the container, nor changes app settings.
"""
import argparse
import asyncio
import os
import pwd
import re
import signal
import sys

DISPLAY_NAME = 'org.gnome.Mutter.DisplayConfig'
DISPLAY_PATH = '/org/gnome/Mutter/DisplayConfig'
PROPERTIES = 'org.freedesktop.DBus.Properties'


def effective_mode(mode, visibility):
    """Sleep a positively hidden Android window without blanking the host."""
    if type(mode) is not int or mode not in (0, 1, 2, 3):
        return None
    return 3 if mode == 0 and visibility == 'hidden' else mode


class Android:
    def __init__(self, execute):
        self.execute = execute

    async def set_screen(self, awake):
        try:
            return await asyncio.wait_for(self._set_screen(awake), 8)
        except TimeoutError:
            return False

    async def _set_screen(self, awake):
        try:
            if await self.execute('status') != 'RUNNING':
                return False
            if await self.execute('getprop', 'sys.boot_completed') != '1':
                return False
            text = await self.execute('dumpsys', 'power')
            state = re.search(r'^\s*mWakefulness=(Awake|Asleep|Dozing|Dreaming)\s*$', text, re.M)
            if not state:
                return False
            target = 'Awake' if awake else 'Asleep'
            if state.group(1) == target:
                return True
            await self.execute('cmd', 'input', 'keyevent',
                               'KEYCODE_WAKEUP' if awake else 'KEYCODE_SLEEP')
            # Android acknowledges key delivery before all display work finishes.
            for _ in range(5):
                text = await self.execute('dumpsys', 'power')
                if re.search(r'^\s*mWakefulness=' + target + r'\s*$', text, re.M):
                    return True
                await asyncio.sleep(0.1)
        except (RuntimeError, OSError):
            pass
        return False


class Controller:
    def __init__(self, android):
        self.android = android
        self.desired = None
        self.owns_sleep = False
        self.reported = None
        self.changed = asyncio.Event()

    def update(self, mode):
        self.desired = mode == 0 if type(mode) is int and mode in (0, 1, 2, 3) else None
        self.changed.set()

    async def reconcile(self):
        target = self.desired
        if target is None:
            # Release our sleep request if the host authority disappears.
            target = True if self.owns_sleep else None
        if target is None:
            return True
        if not target:
            # Cancellation can follow key acceptance but precede readback.
            # Keep cleanup ownership until a verified wake releases it.
            self.owns_sleep = True
        ok = await self.android.set_screen(target)
        if ok:
            self.owns_sleep = not target
            if self.reported != target:
                print('Android display ' + ('awake' if target else 'asleep'), flush=True)
                self.reported = target
        return ok

    async def run(self):
        ok = True
        while True:
            try:
                await asyncio.wait_for(self.changed.wait(), 60 if ok else 5)
            except TimeoutError:
                pass
            self.changed.clear()
            # One writer; a newer event remains pending during this await.
            ok = await self.reconcile()

    async def release(self):
        if self.owns_sleep:
            await self.android.set_screen(True)


async def command(*argv):
    process = await asyncio.create_subprocess_exec(
        *argv, stdin=asyncio.subprocess.DEVNULL, stdout=asyncio.subprocess.PIPE,
        stderr=asyncio.subprocess.DEVNULL, start_new_session=True)
    try:
        out, _ = await asyncio.wait_for(process.communicate(), 5)
    except (TimeoutError, asyncio.CancelledError):
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        await process.wait()
        raise
    if process.returncode:
        raise RuntimeError('Android status/control command failed')
    return out.decode(errors='replace').strip()


async def watch(visibility_helper=None):
    from dbus_next import Message, MessageFlag, MessageType
    from dbus_next.aio import MessageBus

    bus = await MessageBus().connect()
    refresh = asyncio.Event()
    revision = 0
    mode = None
    visibility = 'unknown'

    def output(value):
        print(value if type(value) is int and value in (0, 1, 2, 3) else 'unknown', flush=True)

    def publish():
        output(effective_mode(mode, visibility))

    def update_mode(value):
        nonlocal mode
        mode = value
        publish()

    def message(msg):
        nonlocal revision
        if msg.message_type != MessageType.SIGNAL:
            return
        if (msg.interface == PROPERTIES and msg.path == DISPLAY_PATH
                and msg.member == 'PropertiesChanged' and len(msg.body) == 3
                and msg.body[0] == DISPLAY_NAME
                and ('PowerSaveMode' in msg.body[1] or 'PowerSaveMode' in msg.body[2])):
            revision += 1
            refresh.set()
        elif (msg.interface == 'org.freedesktop.DBus' and msg.member == 'NameOwnerChanged'
              and len(msg.body) == 3 and msg.body[0] == DISPLAY_NAME):
            revision += 1
            update_mode(None)
            refresh.set()

    bus.add_message_handler(message)
    for rule in [
        f"type='signal',sender='{DISPLAY_NAME}',interface='{PROPERTIES}',path='{DISPLAY_PATH}'",
        f"type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',member='NameOwnerChanged',arg0='{DISPLAY_NAME}'",
    ]:
        reply = await bus.call(Message(destination='org.freedesktop.DBus',
            path='/org/freedesktop/DBus', interface='org.freedesktop.DBus',
            member='AddMatch', signature='s', body=[rule]))
        if reply.message_type == MessageType.ERROR:
            raise RuntimeError('Cannot observe host display')

    async def read_mode():
        refresh.set()
        while True:
            await refresh.wait()
            refresh.clear()
            current = revision
            reply = await asyncio.wait_for(bus.call(Message(destination=DISPLAY_NAME, path=DISPLAY_PATH,
                interface=PROPERTIES, member='Get', signature='ss',
                body=[DISPLAY_NAME, 'PowerSaveMode'], flags=MessageFlag.NO_AUTOSTART)), 5)
            if current != revision:
                continue
            if reply.message_type == MessageType.METHOD_RETURN and reply.body:
                update_mode(reply.body[0].value)
            else:
                update_mode(None)

    async def read_visibility():
        nonlocal visibility
        while True:
            process = None
            try:
                process = await asyncio.create_subprocess_exec(
                    visibility_helper, stdin=asyncio.subprocess.DEVNULL,
                    stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL)
                while line := await process.stdout.readline():
                    value = line.strip()
                    visibility = value.decode() if value in (b'visible', b'hidden') else 'unknown'
                    publish()
            except OSError:
                pass
            finally:
                visibility = 'unknown'
                publish()
                if process and process.returncode is None:
                    process.terminate()
                    try:
                        await asyncio.wait_for(process.wait(), 3)
                    except TimeoutError:
                        process.kill()
                        await process.wait()
            await asyncio.sleep(2)

    tasks = [asyncio.create_task(read_mode()),
             asyncio.create_task(bus.wait_for_disconnect())]
    if visibility_helper:
        tasks.append(asyncio.create_task(read_visibility()))
    try:
        done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
        for finished in done:
            finished.result()
    finally:
        update_mode(None)
        for task in tasks:
            task.cancel()
        await asyncio.gather(*tasks, return_exceptions=True)
        bus.disconnect()


async def serve(args):
    user = pwd.getpwnam(args.user)
    prefix = ['-P', '/var/lib/waydroid/lxc', '-n', 'waydroid']

    async def execute(*argv):
        try:
            if argv == ('status',):
                return await command(args.lxc_info, *prefix, '-sH')
            return await command(args.lxc_attach, *prefix, '--clear-env', '--',
                                 '/system/bin/' + argv[0], *argv[1:])
        except TimeoutError as exc:
            raise RuntimeError('Android control timeout') from exc

    controller = Controller(Android(execute))
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in (signal.SIGTERM, signal.SIGINT):
        loop.add_signal_handler(sig, stop.set)

    async def observer():
        while True:
            process = None
            try:
                env = {'PATH': os.environ.get('PATH', ''),
                       'XDG_RUNTIME_DIR': f'/run/user/{user.pw_uid}',
                       'WAYLAND_DISPLAY': os.environ.get('WAYLAND_DISPLAY', 'wayland-0'),
                       'DBUS_SESSION_BUS_ADDRESS': f'unix:path=/run/user/{user.pw_uid}/bus'}
                visibility_args = ['--visibility-helper', args.visibility_helper] if args.visibility_helper else []
                process = await asyncio.create_subprocess_exec(
                    sys.executable, __file__, 'watch', *visibility_args, user=user.pw_uid,
                    group=user.pw_gid, extra_groups=[], env=env,
                    stdin=asyncio.subprocess.DEVNULL, stdout=asyncio.subprocess.PIPE,
                    stderr=asyncio.subprocess.DEVNULL)
                while line := await process.stdout.readline():
                    value = line.strip()
                    controller.update(int(value) if value in (b'0', b'1', b'2', b'3') else None)
            finally:
                controller.update(None)
                if process and process.returncode is None:
                    process.terminate()
                    try:
                        await asyncio.wait_for(process.wait(), 3)
                    except TimeoutError:
                        process.kill()
                        await process.wait()
            await asyncio.sleep(2)

    observe = asyncio.create_task(observer())
    reconcile = asyncio.create_task(controller.run())
    stopped = asyncio.create_task(stop.wait())
    try:
        done, _ = await asyncio.wait([observe, reconcile, stopped],
                                     return_when=asyncio.FIRST_COMPLETED)
        for task in done:
            task.result()
    finally:
        observe.cancel()
        reconcile.cancel()
        stopped.cancel()
        await asyncio.gather(observe, reconcile, stopped, return_exceptions=True)
        await controller.release()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('mode', choices=['watch', 'serve'])
    parser.add_argument('--user')
    parser.add_argument('--lxc-info')
    parser.add_argument('--lxc-attach')
    parser.add_argument('--visibility-helper')
    args = parser.parse_args()
    if args.mode == 'serve' and not all((args.user, args.lxc_info, args.lxc_attach)):
        parser.error('serve requires a user and absolute LXC executable paths')
    if args.visibility_helper and not os.path.isabs(args.visibility_helper):
        parser.error('visibility-helper must be an absolute path')
    asyncio.run(watch(args.visibility_helper) if args.mode == 'watch' else serve(args))


if __name__ == '__main__':
    main()

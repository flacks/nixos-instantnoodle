"""Own the container boundary; publish MPRIS as the desktop user over pipes."""
import argparse
import asyncio
import hashlib
import json
import os
from pathlib import Path
import pwd
import signal
import sys
import uuid

sys.dont_write_bytecode = True
from bridge import MAX_MEDIA_MS, validate, encode_snapshot

COMMANDS = {'play', 'pause', 'playpause', 'next', 'previous', 'stop'}


def allowed_control(value, allowed_ids):
    if not isinstance(value, dict) or not isinstance(value.get('id'), str) or value['id'] not in allowed_ids:
        return False
    command = value.get('command')
    if command == 'seek':
        return (set(value) == {'id', 'command', 'position'} and
                type(value['position']) is int and 0 <= value['position'] <= MAX_MEDIA_MS)
    return set(value) == {'id', 'command'} and isinstance(command, str) and command in COMMANDS


def validate_helper(frame, generation):
    values = validate(frame)
    pid = frame.get('pid')
    if type(pid) is not int or not 1 <= pid < 2**31 or any(not value['id'].startswith(generation + '_s') for value in values):
        raise ValueError('Invalid media helper identity')
    return pid, values


async def bounded_command(argv, data=None):
    process = await asyncio.create_subprocess_exec(*argv, stdin=asyncio.subprocess.PIPE if data is not None else asyncio.subprocess.DEVNULL,
        stdout=asyncio.subprocess.PIPE, stderr=asyncio.subprocess.DEVNULL, start_new_session=True)
    try:
        output, _ = await asyncio.wait_for(process.communicate(data), 8)
        if process.returncode:
            raise RuntimeError('Android media command unavailable')
        return output
    except (TimeoutError, asyncio.CancelledError):
        if process.stdin:
            process.stdin.close()
        try:
            os.killpg(process.pid, signal.SIGKILL)
        except ProcessLookupError:
            pass
        try:
            await asyncio.wait_for(process.wait(), 2)
        except TimeoutError:
            pass
        raise


async def serve(args):
    user = pwd.getpwnam(args.user)
    dex = Path(args.dex).read_bytes()
    assert len(dex) < 262144
    checksum = hashlib.sha256(dex).hexdigest()
    target = '/data/local/tmp/org.mobilelinux.mpris/' + checksum + '.dex'
    prefix = [args.lxc_attach, '-P', '/var/lib/waydroid/lxc', '-n', 'waydroid', '--clear-env', '--']
    android = lambda *command, data=None: bounded_command(prefix + list(command), data)
    stop = asyncio.Event()
    loop = asyncio.get_running_loop()
    for sig in [signal.SIGTERM, signal.SIGINT]:
        loop.add_signal_handler(sig, stop.set)

    retry = 5
    reported = False
    while not stop.is_set():
        helper = publisher = None
        helper_pid = None
        generation = uuid.uuid4().hex
        allowed_ids = set()
        tasks = []
        try:
            if (await android('/system/bin/getprop', 'sys.boot_completed')).strip() != b'1':
                raise RuntimeError('Android not ready')
            environment = json.loads(Path(args.android_env).read_text())
            text = (await android('/system/bin/cat', '/data/system/environ/classpath')).decode()
            for line in text.splitlines():
                fields = line.split(' ', 2)
                if len(fields) == 3 and fields[0] == 'export' and fields[1] in ['BOOTCLASSPATH', 'DEX2OATBOOTCLASSPATH', 'SYSTEMSERVERCLASSPATH']:
                    environment[fields[1]] = fields[2]
            stage = 'set -eu; dir=/data/local/tmp/org.mobilelinux.mpris; test ! -L "$dir"; mkdir -p "$dir"; test "$(stat -c %u "$dir")" = 0; chmod 700 "$dir"; umask 077; cat > "$1"; chmod 444 "$1"; mv -f "$1" "$2"'
            await android('/system/bin/sh', '-c', stage, 'media-stage', target + '.' + generation, target, data=dex)
            envargs = [key + '=' + value for key, value in environment.items()]
            helper = await asyncio.create_subprocess_exec(*prefix, '/system/bin/env', *envargs,
                'CLASSPATH=' + target, '/system/bin/app_process64', '/system/bin', 'org.mobilelinux.MediaBridge', generation,
                stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.DEVNULL, limit=65536, start_new_session=True)
            publisher = await asyncio.create_subprocess_exec(args.publisher_python, str(Path(__file__).with_name('bridge.py')),
                user=user.pw_uid, group=user.pw_gid, extra_groups=[], cwd=user.pw_dir,
                env={'DBUS_SESSION_BUS_ADDRESS': f'unix:path=/run/user/{user.pw_uid}/bus', 'XDG_RUNTIME_DIR': f'/run/user/{user.pw_uid}'},
                stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE,
                stderr=asyncio.subprocess.DEVNULL, limit=1024)

            async def snapshots():
                nonlocal helper_pid, allowed_ids, retry, reported
                while line := await helper.stdout.readline():
                    frame = json.loads(line)
                    pid, values = validate_helper(frame, generation)
                    helper_pid = pid
                    retry = 5
                    if reported:
                        print('Android media connection restored', file=sys.stderr, flush=True)
                        reported = False
                    allowed_ids = {value['id'] for value in values}
                    publisher.stdin.write(encode_snapshot(values))
                    await publisher.stdin.drain()

            async def controls():
                while line := await publisher.stdout.readline():
                    value = json.loads(line)
                    if not allowed_control(value, allowed_ids):
                        continue
                    helper.stdin.write(json.dumps(value, separators=(',', ':')).encode() + b'\n')
                    await helper.stdin.drain()

            tasks = [asyncio.create_task(snapshots()), asyncio.create_task(controls()), asyncio.create_task(stop.wait())]
            done, _ = await asyncio.wait(tasks, return_when=asyncio.FIRST_COMPLETED)
            for task in done:
                task.result()
        except (RuntimeError, ValueError, OSError, TimeoutError, ConnectionError):
            # No media text, payloads or playback history enter the journal.
            if not reported:
                print('Android media connection unavailable; retrying', file=sys.stderr, flush=True)
                reported = True
        finally:
            allowed_ids = set()
            for task in tasks:
                task.cancel()
            await asyncio.gather(*tasks, return_exceptions=True)
            if publisher:
                publisher.stdin.close()
                try:
                    await asyncio.wait_for(publisher.wait(), 3)
                except TimeoutError:
                    publisher.kill()
                    await publisher.wait()
            if helper:
                try:
                    helper.stdin.write(b'{"command":"quit"}\n')
                    await helper.stdin.drain()
                    helper.stdin.close()
                    await asyncio.wait_for(helper.wait(), 3)
                except (TimeoutError, OSError, ConnectionError):
                    if helper_pid:
                        try:
                            commandline = (await android('/system/bin/cat', f'/proc/{helper_pid}/cmdline')).split(b'\0')
                            if b'org.mobilelinux.MediaBridge' in commandline and generation.encode() in commandline:
                                await android('/system/bin/kill', '-TERM', str(helper_pid))
                        except (RuntimeError, OSError, TimeoutError):
                            pass
                    try:
                        os.killpg(helper.pid, signal.SIGKILL)
                    except ProcessLookupError:
                        pass
                    try:
                        await asyncio.wait_for(helper.wait(), 2)
                    except TimeoutError:
                        pass
        if not stop.is_set():
            try:
                await asyncio.wait_for(stop.wait(), retry)
            except TimeoutError:
                pass
            retry = min(retry * 2, 30)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--user', required=True)
    parser.add_argument('--dex', required=True)
    parser.add_argument('--android-env', required=True)
    parser.add_argument('--lxc-attach', required=True)
    parser.add_argument('--publisher-python', required=True)
    asyncio.run(serve(parser.parse_args()))


if __name__ == '__main__':
    main()

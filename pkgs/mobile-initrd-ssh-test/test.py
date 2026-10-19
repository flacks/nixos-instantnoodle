"""Exercise the actual module's startup script and Dropbear in disposable namespaces."""
import json
import os
from pathlib import Path
import signal
import socket
import subprocess
import sys
import time

m = json.loads(Path(sys.argv[1]).read_text())
checks = []

def run(args, **kwargs):
    return subprocess.run(args, text=True, capture_output=True, timeout=12, **kwargs)

def check(condition, name):
    if not condition:
        raise AssertionError(name)
    checks.append(name)

subprocess.run(['ip', 'link', 'set', 'lo', 'up'], check=True)
Path('/etc/passwd').write_text('root:*:0:0:root:/root:/bin/sh\n')
Path('/etc/group').write_text('root:x:0:\n')
Path('/etc/shells').write_text('/bin/sh\n')
Path('/etc/nsswitch.conf').write_text('passwd: files\ngroup: files\n')
Path('/etc/banner').write_text('Isolated initrd SSH test\n')
Path('/etc/boot').mkdir()
Path('/run/ssh-test').mkdir(mode=0o700)
for name in ('owner', 'stranger'):
    r = run([m['keygen'], '-q', '-t', 'ed25519', '-N', '', '-f', '/run/ssh-test/' + name])
    assert r.returncode == 0, r.stderr
keys = Path('/etc/boot/ssh_authorized_keys')
keys.write_text(Path('/run/ssh-test/owner.pub').read_text())

pid = None

def start():
    global pid
    # The daemon keeps stderr open after its startup parent exits.
    with Path('/run/ssh-test/server.log').open('w') as log:
        r = subprocess.run(['/bin/sh', m['script']], stdout=log, stderr=log, timeout=12)
    assert r.returncode == 0, Path('/run/ssh-test/server.log').read_text()
    for _ in range(40):
        if Path('/run/dropbear.pid').exists():
            pid = int(Path('/run/dropbear.pid').read_text())
            break
        time.sleep(.05)
    else:
        raise AssertionError('Dropbear did not record its PID')
    host = next(line for line in Path('/run/boot/ssh-host-key').read_text().splitlines() if line.startswith('ssh-ed25519 '))
    Path('/run/ssh-test/known_hosts').write_text('[127.0.0.1]:2222 ' + host + '\n')


def stop():
    global pid
    if pid is not None:
        os.kill(pid, signal.SIGTERM)
        for _ in range(80):
            with socket.socket() as s:
                if s.connect_ex(('127.0.0.1', 2222)) != 0:
                    break
            time.sleep(.05)
        else:
            raise AssertionError('Dropbear did not stop')
        pid = None
    Path('/run/dropbear.pid').unlink(missing_ok=True)


def ssh(options=(), key='owner', user='root', command='printf authenticated'):
    argv = [m['ssh'], '-F', '/dev/null', '-p', '2222',
            '-o', 'ConnectTimeout=3', '-o', 'BatchMode=yes',
            '-o', 'IdentityAgent=none', '-o', 'IdentitiesOnly=yes',
            '-o', 'StrictHostKeyChecking=yes',
            '-o', 'UserKnownHostsFile=/run/ssh-test/known_hosts',
            '-i', '/run/ssh-test/' + key, *options, user + '@127.0.0.1']
    if command is not None:
        argv.append(command)
    return run(argv)

try:
    start()
    r = ssh()
    if r.returncode != 0:
        raise AssertionError(r.stderr + Path('/run/ssh-test/server.log').read_text())
    check(r.stdout == 'authenticated', 'owner key accepted')
    check(Path('/etc/passwd').read_text().startswith('root:*:'), 'locked password unchanged')
    check(Path('/root/.ssh').stat().st_mode & 0o777 == 0o700 and
          Path('/root/.ssh/authorized_keys').stat().st_mode & 0o777 == 0o600 and
          Path('/etc/dropbear/dropbear_ed25519_host_key').stat().st_mode & 0o777 == 0o600,
          'authorization and host key permissions')
    r = ssh(key='stranger')
    check(r.returncode == 255 and 'Permission denied' in r.stderr, 'wrong key rejected')
    r = ssh(options=['-vv', '-o', 'PubkeyAuthentication=no', '-o', 'PreferredAuthentications=none,password,keyboard-interactive'])
    check(r.returncode == 255 and 'Authentications that can continue: publickey' in r.stderr,
          'none and password methods unavailable')
    r = ssh(user='nobody')
    check(r.returncode == 255, 'unknown user rejected')
    r = ssh(options=['-W', '127.0.0.1:2222'], command=None)
    check(r.returncode == 255, 'local forwarding rejected')
    r = ssh(options=['-N', '-R', '127.0.0.1:0:127.0.0.1:2222', '-o', 'ExitOnForwardFailure=yes'], command=None)
    check(r.returncode == 255, 'remote forwarding rejected')
    check('Fingerprint: SHA256:' in Path('/run/boot/ssh-host-key').read_text(), 'host fingerprint available for display')
    Path('/root/.ssh/authorized_keys').write_text('malformed-key\n')
    r = ssh()
    check(r.returncode == 255 and 'Permission denied' in r.stderr, 'malformed authorization fails closed')
    stop()
    keys.unlink()
    r = run(['/bin/sh', m['script']])
    check(r.returncode != 0 and not Path('/run/dropbear.pid').exists(), 'missing authorization prevents startup')
finally:
    stop()

version = run([m['dropbear'], '-V'])
print(json.dumps({'passed': True, 'dropbear_version': (version.stdout + version.stderr).strip(),
                  'config_checks': m['configChecks'], 'runtime_checks': len(checks), 'checks': checks,
                  'isolation': 'disposable mount/PID/network namespaces', 'persistent_private_keys': False}))

"""Guest-only state/recovery proof. Print success only after both proofs pass."""
from contextlib import redirect_stdout
import io
import json
import os
from pathlib import Path
import re
import runpy
import signal
import stat
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled')
assert len(sys.argv) == 2
crash_args = [arg.split('=', 1)[1] for arg in Path('/proc/cmdline').read_text().split()
              if arg.startswith('fixture.crash=')]
assert len(crash_args) <= 1
crash_point = crash_args[0] if crash_args else None
assert crash_point in (None, 'written', 'file-synced', 'renamed', 'directory-synced')


def checkpoint(phase, before):
    # Opt-in failure injection in the disposable x86 guest. Stop the writer so
    # the host can SIGKILL QEMU before it reaches any later transaction step.
    if phase == crash_point:
        print('MOBILE_STATE_CHECKPOINT: ' + json.dumps(dict(
            phase=phase, before=before, after=before + 1,
            generation=proof['generation'],
            boot_id=Path('/proc/sys/kernel/random/boot_id').read_text().strip())), flush=True)
        os.kill(os.getpid(), signal.SIGSTOP)
        raise RuntimeError('Interrupted writer must not resume')


capture = io.StringIO()
with redirect_stdout(capture):
    runpy.run_path(sys.argv[1])
line = capture.getvalue().strip()
assert line.startswith('MOBILE_ROOT_PROOF: ')
proof = json.loads(line.removeprefix('MOBILE_ROOT_PROOF: '))
assert proof['passed']
assert Path('/run/mobile-authenticated-canary').is_file()
assert not Path('/run/mobile-state-pwned').exists()
assert str(Path('/etc/systemd/system/mobile-state-canary.service').resolve()).startswith('/nix/store/')
assert not Path('/etc/systemd/system/evil.service').exists()
assert not Path('/nix/var/nix/profiles/system').exists()
assert not Path('/run/mobile-state-backing').exists()
assert not Path('/run/mobile-state-key').exists()
status = Path('/run/mobile-state-result').read_text().strip()
mounts = [line.split() for line in Path('/proc/self/mountinfo').read_text().splitlines()]
data = Path('/var/lib/mobile-data')
state_mounts = [m for m in mounts if m[4] == str(data)]
if status == 'unlocked':
    assert len(state_mounts) == 1
    mount = state_mounts[0]
    assert mount[3] == '/data' and mount[mount.index('-') + 1] == 'ext4'
    assert {'rw', 'nodev', 'nosuid', 'noexec'} <= set(mount[5].split(','))
    device = os.stat('/dev/mapper/mobile-state-fixture').st_rdev
    assert os.stat(data).st_dev == device != os.stat('/').st_dev
    assert [m[4] for m in mounts if m[2] == mount[2]] == [str(data)]
    fd = os.open(data / 'counter', os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
    try:
        st = os.fstat(fd)
        assert stat.S_ISREG(st.st_mode) and st.st_nlink == 1 and st.st_size <= 10
        value = os.read(fd, 11)
        assert re.fullmatch(rb'[0-9]{1,9}\n', value)
        before = int(value)
        assert before < 999999999
    finally:
        os.close(fd)
    # A durable replacement chooses either the committed old value or new
    # value. Stale counter.next is data, never an alternate boot selector.
    fd, name = tempfile.mkstemp(prefix='.counter-', dir=data)
    try:
        with os.fdopen(fd, 'wb') as out:
            out.write(str(before + 1).encode() + b'\n')
            out.flush()
            checkpoint('written', before)
            os.fsync(out.fileno())
            checkpoint('file-synced', before)
        os.replace(name, data / 'counter')
        checkpoint('renamed', before)
        directory = os.open(data, os.O_RDONLY | os.O_DIRECTORY | os.O_NOFOLLOW)
        try:
            os.fsync(directory)
            checkpoint('directory-synced', before)
        finally:
            os.close(directory)
    finally:
        if os.path.exists(name):
            os.unlink(name)
    state = dict(mode='unlocked', counter_before=before, counter_after=before + 1,
                 allowed_mount=str(data), mount_flags=mount[5],
                 hostile_data_present=(data / 'systemd/system/evil.service').is_file(),
                 stale_write_ignored=(data / 'counter.next').is_file())
else:
    assert status in ('recovery:requested', 'recovery:missing', 'recovery:size',
                      'recovery:header', 'recovery:unlock', 'recovery:filesystem', 'recovery:layout')
    assert not state_mounts and not list(data.iterdir())
    assert not Path('/dev/mapper/mobile-state-fixture').exists()
    state = dict(mode='recovery', reason=status.split(':')[1], state_mounted=False,
                 state_mapper_closed=True)
proof.update(state=state, boot_id=Path('/proc/sys/kernel/random/boot_id').read_text().strip(),
             authenticated_canary=True, hostile_startup_executed=False,
             phone_encryption=False, public_fixture_key=True)
print('MOBILE_ROOT_PROOF: ' + json.dumps(proof), flush=True)

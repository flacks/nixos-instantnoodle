"""Consume an authenticated fixture plan through dm-verity, never a raw mount.

Only the test harness calls this module. It is not an unlock or stage-1 service.
The harness owns the private RAM directory and serializes all fixture changes.
"""
import errno
import os
from pathlib import Path
import re
import stat
import subprocess
import tempfile


def run(*args, check=True, pass_fds=()):
    p = subprocess.run([str(a) for a in args], capture_output=True,
                       timeout=30, pass_fds=pass_fds)
    if check and p.returncode:
        raise RuntimeError((args[0], p.returncode, p.stderr.decode(errors="replace")))
    return p


def preflight():
    assert os.geteuid() == 0
    assert len(Path('/proc/swaps').read_text().splitlines()) == 1
    assert run('findmnt', '-n', '-o', 'FSTYPE', '-T', '/run').stdout.strip() == b'tmpfs'
    assert 'verity' in run('dmsetup', 'targets').stdout.decode()
    assert os.readlink('/proc/self/ns/mnt') != os.readlink('/proc/1/ns/mnt')


def consume(root, plan, reader, *, cross_mount=False):
    assert plan['result'] == 'OK'
    path = root / 'stage2_a.img'
    fd = os.open(path, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK | os.O_CLOEXEC)
    loop, opened, mounted, bound = None, False, False, False
    outcome = {'mapped': False, 'mounted': False}
    try:
        st = os.fstat(fd)
        assert stat.S_ISREG(st.st_mode) and 0 < st.st_size <= 32 * 1024 * 1024
        assert 0 < plan['data_bytes'] == plan['tree_offset'] < st.st_size
        assert plan['tree_offset'] + plan['tree_bytes'] <= st.st_size
        with tempfile.TemporaryDirectory(prefix='consumer-', dir=root) as tmp:
            target = Path(tmp)
            name = root.name + '-' + target.name
            mapper = Path('/dev/mapper') / name
            assert not mapper.exists()
            try:
                # Bind the already-open regular inode, not a second path lookup.
                loop = run('losetup', '--find', '--show', '--read-only',
                           f'/proc/self/fd/{fd}', pass_fds=(fd,)).stdout.decode().strip()
                assert re.fullmatch(r'/dev/loop\d+', loop)
                assert run('blockdev', '--getro', loop).stdout.strip() == b'1'
                run('veritysetup', 'open', loop, name, loop, plan['root_hash'],
                    '--no-superblock', '--format=1', '--hash=sha256',
                    '--data-block-size=4096', '--hash-block-size=4096',
                    '--data-blocks=' + str(plan['data_bytes'] // 4096),
                    '--hash-offset=' + str(plan['tree_offset']), '--salt=' + plan['salt'])
                opened = outcome['mapped'] = True
                assert run('blockdev', '--getro', mapper).stdout.strip() == b'1'
                table = run('dmsetup', 'table', name).stdout.decode().split()
                assert len(table) == 13 and table[:4] == [
                    '0', str(plan['data_bytes'] // 512), 'verity', '1']
                assert table[9:] == [str(plan['tree_offset'] // 4096), 'sha256',
                                     plan['root_hash'], plan['salt']]
                try:
                    contents = mapper.read_bytes()
                except OSError as exc:
                    if exc.errno != errno.EIO:
                        raise
                    phase = 'verity'
                    outcome['read'] = 'EIO'
                else:
                    assert len(contents) == plan['data_bytes']
                    outcome['read'] = 'all verified blocks'
                    run('mount', '-t', 'squashfs', '-o', 'ro,nodev,nosuid,noexec', mapper, target)
                    mounted = outcome['mounted'] = True
                    if cross_mount:
                        # Deliberately overlay a valid init with an unverified
                        # host file; the reader must reject this mount crossing.
                        run('mount', '--bind', root / 'outside-marker',
                            target / plan['generation'].lstrip('/'))
                        bound = True
                    p = run(reader, target, plan['generation'], check=False)
                    assert p.returncode in (0, 1), p.stderr
                    phase = 'generation' if p.returncode else 'accepted'
                    if not p.returncode:
                        outcome['selected_marker'] = p.stdout.decode().strip()
                status = run('dmsetup', 'status', name).stdout.decode().split()
                assert status[2:4] == ['verity', 'C' if phase == 'verity' else 'V']
                outcome['status'] = status[3]
            finally:
                if bound:
                    run('umount', target / plan['generation'].lstrip('/'))
                if mounted:
                    run('umount', target)
                if opened:
                    run('veritysetup', 'close', name)
                if loop:
                    run('losetup', '--detach', loop)
            assert not mapper.exists()
        assert not run('losetup', '--associated', path).stdout.strip()
        outcome['cleaned_up'] = True
        plan['kernel'] = outcome
        if 'selected_marker' in outcome:
            plan['selected_marker'] = outcome['selected_marker']
        return phase, plan
    finally:
        os.close(fd)

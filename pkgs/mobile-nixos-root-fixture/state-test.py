"""Disposable LUKS state across AVB/verity VM boots; never opens host devices."""
import hashlib
import json
import os
from pathlib import Path
import resource
import runpy
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled')
assert len(sys.argv) == 5
fixtures, verifier = map(Path, sys.argv[1:3])
vm, handoff = (runpy.run_path(p) for p in sys.argv[3:])
results, boot_ids = [], set()
initial_fds = set(os.listdir('/proc/self/fd'))


def bounded():
    resource.setrlimit(resource.RLIMIT_AS, (128 * 1024**2, 128 * 1024**2))


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


with tempfile.TemporaryDirectory(prefix='mobile-state-avb-', dir='/dev/shm') as scratch:
    root = Path(scratch)
    os.chmod(root, 0o700)
    # Keep the signed root shared and read-only. Only this bounded RAM file is
    # ever attached writable; no host loop, mount, mapper or root privilege.
    state = root / 'state.img'
    def blank(size=128 * 1024**2):
        with state.open('wb') as f:
            f.truncate(size)
        os.chmod(state, 0o600)

    def boot(name, action='unlock', *, before=None, recovery=None, missing=False, hostile=False):
        command = [str(verifier), str(fixtures), str(fixtures / 'owner.avbpubkey'), '42']
        with handoff['verify_boot'](command, bounded) as (p, boot_fd):
            assert p.returncode == 0, (p.stdout, p.stderr)
            plan = json.loads(p.stdout)
            assert plan['result'] == 'OK' and plan['salt'] == '64' * 32
            assert plan['tree_offset'] == plan['data_bytes'] and plan['data_bytes'] % 4096 == 0
            kernel, initrd = handoff['boot_parts'](handoff['checked_boot'](boot_fd), vm['BASE_CMDLINE'])
            with handoff['sealed_payload'](kernel, 'state-kernel') as kfd, \
                 handoff['sealed_payload'](initrd, 'state-initrd') as ifd:
                rfd = os.open(fixtures / 'stage2_a.img', os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
                sfd = None
                try:
                    if not missing:
                        sfd = os.open(state, os.O_RDWR | os.O_NOFOLLOW | os.O_CLOEXEC)
                        assert 0 < os.fstat(sfd).st_size <= 128 * 1024**2
                    proof = vm['boot'](f'/proc/self/fd/{rfd}', f'/proc/self/fd/{kfd}',
                        f'/proc/self/fd/{ifd}', plan['generation'], plan['root_hash'],
                        plan['data_bytes'] // 4096, 'good', pass_fds=(rfd, kfd, ifd) + (() if missing else (sfd,)),
                        state_disk=None if missing else f'/proc/self/fd/{sfd}', state_action=action)
                finally:
                    os.close(rfd)
                    if sfd is not None:
                        os.close(sfd)
            assert proof['generation'] + '/init' == plan['generation']
            assert proof['boot_id'] not in boot_ids
            boot_ids.add(proof['boot_id'])
            observed = proof['state']
            if recovery:
                assert observed['mode'] == 'recovery' and observed['reason'] == recovery, observed
                assert observed['state_mapper_closed'] and not observed['state_mounted']
            else:
                assert observed['mode'] == 'unlocked' and observed['counter_before'] == before, observed
                assert observed['counter_after'] == before + 1
                assert observed['hostile_data_present'] == hostile and observed['stale_write_ignored'] == hostile
            assert proof['authenticated_canary'] and not proof['hostile_startup_executed']
            result = dict(case=name, passed=True, proof=proof, sealed_boot_handoff=True)
            results.append(result)
            print(json.dumps(result), flush=True)

    blank()
    blank_hash = digest(state)
    boot('unformatted state enters recovery without formatting', recovery='header')
    assert digest(state) == blank_hash
    boot('explicit fixture provisioning', 'seed', before=0)
    with state.open('rb') as f:
        assert f.read(6) == b'LUKS\xba\xbe'
    boot('committed data survives a fresh VM boot', before=1)
    committed = digest(state)
    boot('wrong key enters verified recovery', 'wrong-key', recovery='unlock')
    assert digest(state) == committed
    boot('correct key still opens after failed unlock', before=2)
    committed = digest(state)
    boot('explicit recovery does not open state', 'recovery', recovery='requested')
    assert digest(state) == committed
    boot('missing state device still reaches verified recovery', recovery='missing', missing=True)
    boot('state retained after explicit and missing-device recovery', before=3)
    blank()
    boot('hostile units and generation selectors are not imported', 'seed-hostile', before=0, hostile=True)
    boot('hostile startup paths stay inert on next boot', before=1, hostile=True)
    for action, reason in (('seed-symlink', 'layout'), ('seed-counter-link', 'layout'),
                           ('seed-bad-data', 'layout'), ('seed-bad-fs', 'filesystem')):
        blank()
        boot(action + ' enters recovery', action, recovery=reason)
        committed = digest(state)
        boot(action + ' remains recoverable on next boot', recovery=reason)
        assert digest(state) == committed
    # Destroy both LUKS metadata headers in the disposable copy. Normal boot
    # must neither reinitialize it nor fall back to an unverified root.
    with state.open('r+b') as f:
        f.write(b'\0' * (2 * 1024**2))
    committed = digest(state)
    boot('damaged LUKS headers enter recovery', recovery='header')
    assert digest(state) == committed
    blank(64 * 1024**2)
    committed = digest(state)
    boot('unexpected state geometry enters recovery', recovery='size')
    assert digest(state) == committed
assert not root.exists()
assert set(os.listdir('/proc/self/fd')) == initial_fds
print(json.dumps(dict(passed=True, tests=len(results), results=results,
    sealed_boot_handoff=True, disposable_luks=True, public_fixture_key=True,
    independent_boots=len(boot_ids), fixtures_removed=True, descriptors_closed=True,
    hardware_boot_trust=False, phone_encryption=False, automatic_key_release=False)), flush=True)

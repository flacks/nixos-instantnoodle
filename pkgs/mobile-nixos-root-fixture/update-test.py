"""Host-modeled update policy plus real AVB/verity/LUKS VM interruptions.

The rollback floor and confirmation receipts are trusted host memory, not
firmware or secure storage. The ordinary boot-choice file is only a hint.
"""
import hashlib
import json
import os
from pathlib import Path
import resource
import runpy
import selectors
import signal
import stat
import subprocess
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled')
assert len(sys.argv) == 6
fixtures, verifier = map(Path, sys.argv[1:3])
vm, handoff = (runpy.run_path(p) for p in sys.argv[3:5])
installer = sys.argv[5]
results, boot_ids = [], set()
initial_fds = set(os.listdir('/proc/self/fd'))
parts = ('stage2_a.img', 'boot_a.img', 'vbmeta_a.img')


def record(name, **fields):
    result = dict(case=name, passed=True, **fields)
    results.append(result)
    print(json.dumps(result), flush=True)


def bounded():
    resource.setrlimit(resource.RLIMIT_AS, (128 * 1024**2, 128 * 1024**2))


def digest(path):
    with path.open('rb') as f:
        return hashlib.file_digest(f, 'sha256').hexdigest()


with tempfile.TemporaryDirectory(prefix='mobile-update-', dir='/dev/shm') as scratch:
    root = Path(scratch)
    root.chmod(0o700)
    slots = {slot: root / slot for slot in ('a', 'b')}
    for path in slots.values():
        path.mkdir()
    state = root / 'state.img'
    with state.open('wb') as f:
        f.truncate(128 * 1024**2)
    state.chmod(0o600)
    choice = root / 'choice.json'
    floor = 42  # Modeled tamper-protected value: never read from choice.json.
    confirmed = {}

    def fingerprint(slot):
        return {name: digest(slots[slot] / name) for name in parts}

    def install(slot, version, stop='none'):
        confirmed.pop(slot, None)
        for path in slots[slot].iterdir():
            path.unlink()
        command = [sys.executable, '-I', installer, str(fixtures / version), str(slots[slot]), stop]
        if stop == 'none':
            subprocess.run(command, check=True, capture_output=True, timeout=60)
            return
        with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.PIPE) as proc, \
             selectors.DefaultSelector() as selector:
            selector.register(proc.stdout, selectors.EVENT_READ)
            try:
                assert selector.select(timeout=60), 'Installer checkpoint timeout'
                assert proc.stdout.readline().decode().strip() == stop
                proc.kill()
                assert proc.wait(timeout=5) == -signal.SIGKILL
            finally:
                if proc.poll() is None:
                    proc.kill()
                    proc.wait(timeout=5)

    def save_choice(active, pending=None, tries=0):
        data = json.dumps(dict(active=active, pending=pending, tries=tries)).encode()
        temp = root / 'choice.next'
        with temp.open('wb') as f:
            f.write(data); f.flush(); os.fsync(f.fileno())
        temp.replace(choice)
        fd = os.open(root, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(fd)
        finally:
            os.close(fd)

    def read_choice():
        # A torn, stale or forged hint cannot supply a key, floor or generation.
        try:
            fd = os.open(choice, os.O_RDONLY | os.O_NOFOLLOW | os.O_NONBLOCK)
            try:
                info = os.fstat(fd)
                assert stat.S_ISREG(info.st_mode) and 0 < info.st_size <= 256
                data = os.read(fd, 257)
                assert len(data) == info.st_size
                value = json.loads(data)
            finally:
                os.close(fd)
            assert set(value) == {'active', 'pending', 'tries'}
            assert value['active'] in slots and value['pending'] in (None, 'a', 'b')
            assert value['pending'] != value['active']
            assert type(value['tries']) is int and value['tries'] in (0, 1)
            return value
        except (OSError, ValueError, TypeError, AssertionError):
            return dict(active='a', pending=None, tries=0)

    def attempt(slot, action='unlock', crash=None):
        try:
            bundle = fingerprint(slot)
        except FileNotFoundError:
            bundle = None  # Let libavb classify an incompletely installed slot.
        command = [str(verifier), str(slots[slot]), str(fixtures / 'a/owner.avbpubkey'), str(floor)]
        with handoff['verify_boot'](command, bounded) as (p, boot_fd):
            plan = json.loads(p.stdout)
            assert p.returncode in (0, 1)
            if p.returncode:
                assert boot_fd is None and set(plan) == {'result'}
                return dict(slot=slot, rejected='avb:' + plan['result'])
            assert plan['result'] == 'OK' and plan['rollback_index'] >= floor
            assert bundle is not None
            assert plan['salt'] == '64' * 32 and plan['tree_offset'] == plan['data_bytes']
            kernel, initrd = handoff['boot_parts'](handoff['checked_boot'](boot_fd), vm['BASE_CMDLINE'])
            with handoff['sealed_payload'](kernel, 'update-kernel') as kfd, \
                 handoff['sealed_payload'](initrd, 'update-initrd') as ifd:
                rfd = os.open(slots[slot] / 'stage2_a.img', os.O_RDONLY | os.O_NOFOLLOW)
                sfd = os.open(state, os.O_RDWR | os.O_NOFOLLOW)
                try:
                    try:
                        proof = vm['boot'](f'/proc/self/fd/{rfd}', f'/proc/self/fd/{kfd}',
                            f'/proc/self/fd/{ifd}', plan['generation'], plan['root_hash'],
                            plan['data_bytes'] // 4096, 'good', pass_fds=(rfd, kfd, ifd, sfd),
                            state_disk=f'/proc/self/fd/{sfd}', state_action=action, crash_point=crash)
                    except vm['GuestRejected'] as exc:
                        return dict(slot=slot, rejected='guest:' + str(exc))
                finally:
                    os.close(rfd); os.close(sfd)
            observed = proof['checkpoint'] if proof.get('interrupted') else proof
            assert observed['generation'] + '/init' == plan['generation']
            assert observed['boot_id'] not in boot_ids
            boot_ids.add(observed['boot_id'])
            assert fingerprint(slot) == bundle, 'Bundle changed while guest ran'
            return dict(slot=slot, plan=plan, proof=proof, bundle=bundle)

    def select(action='unlock', crash=None):
        hint = read_choice()
        order = []
        if hint['pending'] and hint['tries']:
            order.append(hint['pending'])
            # Consume the trial BEFORE entering the guest. A killed guest
            # cannot mark itself successful or gain another automatic trial
            # while this hint survives. Forged hints cannot bypass AVB/floor,
            # but replay-resistant retry counts need trusted persistent state.
            save_choice(hint['active'], hint['pending'], 0)
        order += [hint['active'], *slots]
        seen, rejected = set(), []
        for slot in order:
            if slot in seen or (slot == hint['pending'] and not hint['tries']):
                continue
            seen.add(slot)
            result = attempt(slot, action, crash)
            if 'rejected' in result:
                rejected.append(result)
                continue
            result['earlier_rejections'] = rejected
            return result
        return dict(no_bootable_slot=True, rejected=rejected)

    def confirm(result):
        proof = result.get('proof', {})
        if not proof.get('passed') or proof.get('state', {}).get('mode') != 'unlocked':
            raise ValueError('Only a completed normal guest boot may be confirmed')
        slot = result['slot']
        if fingerprint(slot) != result['bundle']:
            raise ValueError('Cannot confirm a bundle changed since its boot')
        confirmed[slot] = dict(index=result['plan']['rollback_index'], files=result['bundle'])
        save_choice(slot)

    def advance_floor():
        if set(confirmed) != set(slots):
            return floor
        for slot, receipt in confirmed.items():
            assert fingerprint(slot) == receipt['files'], 'Changed confirmed bundle'
        return max(floor, min(receipt['index'] for receipt in confirmed.values()))

    def normal(result, slot, before):
        assert result['slot'] == slot and result['proof']['passed']
        observed = result['proof']['state']
        assert observed['mode'] == 'unlocked' and observed['counter_before'] == before, observed
        assert observed['counter_after'] == before + 1
        return before + 1

    install('a', 'a')
    save_choice('a')
    result = select('seed')
    counter = normal(result, 'a', 0)
    confirm(result)
    generation_a = result['plan']['generation']
    record('confirmed original generation', result=result, floor=floor)
    original = fingerprint('a')
    for stop in ('partial-root', 'boot-published', 'vbmeta-published'):
        install('b', 'b', stop)
        assert fingerprint('a') == original
        if stop != 'vbmeta-published':
            save_choice('a', 'b', 1)
        else:
            # Complete files do not by themselves activate the new generation.
            save_choice('a')
        result = select()
        counter = normal(result, 'a', counter)
        if stop != 'vbmeta-published':
            assert result['earlier_rejections'][0]['slot'] == 'b'
        record('installer SIGKILL at ' + stop + ' preserves old boot', result=result, installer_sigkill=True)
    install('b', 'b')

    def flip(path, offset):
        with path.open('r+b') as f:
            f.seek(offset); byte = f.read(1); assert byte
            f.seek(offset); f.write(bytes([byte[0] ^ 1]))

    for name, part, expected in [('boot', 'boot_a.img', 'avb:ERROR_VERIFICATION'),
                                ('root', 'stage2_a.img', 'guest:data')]:
        flip(slots['b'] / part, 8192)
        save_choice('a', 'b', 1)
        result = select()
        counter = normal(result, 'a', counter)
        assert result['earlier_rejections'][0]['rejected'] == expected
        record('damaged candidate ' + name + ' falls back', result=result)
        flip(slots['b'] / part, 8192)
    save_choice('a', 'b', 1)
    result = select(crash='file-synced')
    assert result['slot'] == 'b' and result['proof']['vm_sigkill']
    assert read_choice()['active'] == 'a' and read_choice()['tries'] == 0 and floor == 42
    try:
        confirm(result)
    except ValueError:
        pass
    else:
        raise AssertionError('Interrupted trial was confirmed')
    record('killed trial cannot confirm or advance rollback floor', result=result)
    flip(slots['a'] / 'boot_a.img', 8192)
    before_retry = digest(state)
    result = select()
    assert result['no_bootable_slot'] and [r['slot'] for r in result['rejected']] == ['a']
    assert digest(state) == before_retry
    record('damaged active slot cannot retry an exhausted candidate', result=result)
    flip(slots['a'] / 'boot_a.img', 8192)
    result = select()
    counter = normal(result, 'a', counter)
    record('consumed trial falls back on the next boot', result=result)
    save_choice('a', 'b', 1)
    result = select()
    counter = normal(result, 'b', counter)
    assert result['plan']['generation'] != generation_a and result['plan']['rollback_index'] == 43
    flip(slots['b'] / 'boot_a.img', 8192)
    try:
        confirm(result)
    except ValueError:
        pass
    else:
        raise AssertionError('Changed bundle accepted a stale confirmation')
    assert 'b' not in confirmed and read_choice()['active'] == 'a' and floor == 42
    record('changed bundle cannot reuse an earlier successful boot proof')
    flip(slots['b'] / 'boot_a.img', 8192)
    confirm(result)
    floor = advance_floor()
    assert floor == 42
    record('confirmed update retains floor compatible with old slot', result=result, floor=floor)
    install('a', 'b')
    save_choice('b', 'a', 1)
    result = select()
    counter = normal(result, 'a', counter)
    confirm(result)
    floor = advance_floor()
    assert floor == 43
    record('floor advances only after both replacements boot successfully', result=result, floor=floor)
    install('a', 'a')  # Replay a formerly authentic older bundle.
    choice.write_text('{"active":"a","pending":null,"tries":0,"floor":0}')
    result = select()
    counter = normal(result, 'b', counter)
    assert result['earlier_rejections'][0]['rejected'] == 'avb:ERROR_ROLLBACK_INDEX' and floor == 43
    record('replayed image and forged writable floor cannot downgrade', result=result, floor=floor)
    flip(slots['b'] / 'boot_a.img', 8192)
    before_repair = digest(state)
    result = select()
    assert result['no_bootable_slot'] and len(result['rejected']) == 2
    assert digest(state) == before_repair
    record('no eligible generation fails closed without touching encrypted state', result=result)
    flip(slots['b'] / 'boot_a.img', 8192)
    choice.write_text('{"active":')  # Interrupted ordinary boot-choice write.
    result = select('recovery')
    assert result['slot'] == 'b' and result['proof']['state']['mode'] == 'recovery'
    assert result['proof']['state']['state_mapper_closed'] and digest(state) == before_repair
    record('torn choice still reaches eligible verified recovery', result=result)
    for phase in ('written', 'file-synced', 'renamed', 'directory-synced'):
        interrupted = attempt('b', crash=phase)
        checkpoint = interrupted['proof']['checkpoint']
        assert checkpoint['before'] == counter and interrupted['proof']['vm_sigkill']
        record('state write VM SIGKILL after ' + phase, result=interrupted)
        result = attempt('b')
        recovered = result['proof']['state']['counter_before']
        allowed = ({counter} if phase in ('written', 'file-synced') else
                   {counter + 1} if phase == 'directory-synced' else {counter, counter + 1})
        assert recovered in allowed, (phase, recovered, allowed)
        counter = normal(result, 'b', recovered)
        record('state recovers after ' + phase, result=result, allowed_previous_values=sorted(allowed))
assert not root.exists()
assert set(os.listdir('/proc/self/fd')) == initial_fds
print(json.dumps(dict(passed=True, tests=len(results), results=results, observed_boots=len(boot_ids),
    vm_sigkills=5, installer_sigkills=3, modeled_rollback_floor=True,
    fixtures_removed=True, descriptors_closed=True, hardware_boot_trust=False,
    phone_encryption=False, physical_power_loss=False)), flush=True)

"""AVB-authenticated boot payload and large-root plan consumed by the real VM."""
from contextlib import contextmanager, nullcontext
import errno
import fcntl
import mmap
import socket
import hashlib
import json
import os
from pathlib import Path
import resource
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled')
assert len(sys.argv) == 6
fixtures, verifier, small_verifier = map(Path, sys.argv[1:4])
vm = runpy.run_path(sys.argv[4])
handoff = runpy.run_path(sys.argv[5])
results = []
initial_fds = set(os.listdir('/proc/self/fd'))
limit = 128 * 1024**2


def record(name, **fields):
    result = dict(case=name, passed=True, **fields)
    results.append(result)
    print(json.dumps(result), flush=True)


def bounded():
    resource.setrlimit(resource.RLIMIT_AS, (limit, limit))


with tempfile.TemporaryDirectory(prefix='mobile-root-avb-', dir='/dev/shm') as scratch:
    root = Path(scratch)
    os.chmod(root, 0o700)
    stage2 = root / 'stage2_a.img'
    shutil.copyfile(fixtures / 'stage2_a.img', stage2)
    original_size = stage2.stat().st_size
    assert original_size > 32 * 1024**2

    def restore_metadata(name='vbmeta_a.img'):
        shutil.copyfile(fixtures / name, root / 'vbmeta_a.img')
        shutil.copyfile(fixtures / 'boot_a.img', root / 'boot_a.img')

    @contextmanager
    def verified(*, accepted=True, key='owner.avbpubkey', floor=42, binary=verifier):
        command = [str(binary), str(root), str(fixtures / key), str(floor)]
        transport = (handoff['verify_boot'](command, bounded) if binary == verifier else
            nullcontext((subprocess.run(command, capture_output=True, text=True,
                                        timeout=30, preexec_fn=bounded), None)))
        with transport as (p, fd):
            assert p.returncode in (0, 1), (p.returncode, p.stderr)
            data = json.loads(p.stdout)
            if accepted:
                assert p.returncode == 0 and data['result'] == 'OK', (data, p.stderr)
                assert data['salt'] == '64' * 32 and data['tree_offset'] == data['data_bytes']
                assert data['data_bytes'] % 4096 == 0 and 0 < data['data_bytes'] <= 2 * 1024**3
                assert data['rollback_index'] == 42 and fd is not None
            else:
                assert p.returncode == 1 and set(data) == {'result'} and fd is None, (data, p.stderr)
            yield data, fd

    def verify(**kwargs):
        with verified(**kwargs) as (data, _):
            return data

    def reject(name, **kwargs):
        data = verify(accepted=False, **kwargs)
        record(name, phase='avb', result=data['result'], vm_started=False)

    restore_metadata()
    plan = verify()
    record('large root accepted under 128 MiB address-space limit', phase='avb',
           vm_started=False, data_bytes=plan['data_bytes'], memory_limit_bytes=limit)
    reject('default small-root bound still rejects large root', binary=small_verifier)
    reject('wrong trust anchor', key='wrong.avbpubkey')
    reject('modeled rollback floor rejects index 42', floor=43)
    for name in ('wrong-signer', 'disabled-1', 'disabled-2', 'disabled-3',
                 'misplaced-tree', 'overflow-tree', 'truncated-tree-description'):
        restore_metadata(name + '.img')
        reject(name)

    def flip(path, offset):
        with path.open('r+b') as f:
            f.seek(offset); value = f.read(1); assert len(value) == 1
            f.seek(offset); f.write(bytes([value[0] ^ 1]))

    restore_metadata()
    vbmeta = (root / 'vbmeta_a.img').read_bytes()
    flip(root / 'vbmeta_a.img', 256 + struct.unpack_from('>Q', vbmeta, 48)[0])
    reject('damaged signature')
    restore_metadata()
    flip(root / 'vbmeta_a.img', vbmeta.index(plan['generation'].encode()) + 11)
    reject('unsigned generation change')
    boot_image = (fixtures / 'boot_a.img').read_bytes()
    assert boot_image[:8] == b'ANDROID!'
    assert struct.unpack_from('<II', boot_image, 36) == (4096, 2)
    kernel_size = struct.unpack_from('<I', boot_image, 8)[0]
    ramdisk_size = struct.unpack_from('<I', boot_image, 16)[0]
    ramdisk_offset = 4096 + (kernel_size + 4095) // 4096 * 4096
    dtb_offset = ramdisk_offset + (ramdisk_size + 4095) // 4096 * 4096
    for name, offset in (('kernel', 4096), ('initrd', ramdisk_offset),
                         ('unused DTB marker', dtb_offset), ('boot command line', 64)):
        restore_metadata()
        flip(root / 'boot_a.img', offset)
        reject('modified ' + name)
    for name in ('boot_a.img', 'vbmeta_a.img'):
        restore_metadata()
        with (root / name).open('r+b') as f:
            f.truncate(32 * 1024**2 + 1)
        reject('oversized ' + name)
    restore_metadata()
    with stage2.open('r+b') as f:
        f.truncate(8 * 1024**3)
    verify()
    record('stage2 bound includes exactly 8 GiB without reading root data', phase='avb', vm_started=False)
    with stage2.open('r+b') as f:
        f.truncate(8 * 1024**3 + 1)
    reject('stage2 exceeds 8 GiB bound')
    with stage2.open('r+b') as f:
        f.truncate(original_size)
    held = root / 'held-stage2.img'
    stage2.rename(held)
    stage2.symlink_to(held)
    reject('stage2 symlink refused')
    stage2.unlink()
    os.mkfifo(stage2, 0o600)
    reject('stage2 FIFO refused without blocking')
    stage2.unlink()
    held.rename(stage2)
    with stage2.open('r+b') as f:
        f.truncate(plan['tree_offset'])
    reject('truncated actual root tree')
    shutil.copyfile(fixtures / 'stage2_a.img', stage2)

    restore_metadata()
    with verified() as (_, fd):
        authenticated_boot = handoff['checked_boot'](fd)
        assert authenticated_boot == boot_image[:len(authenticated_boot)]
        payloads = handoff['boot_parts'](authenticated_boot, vm['BASE_CMDLINE'])
        payload_hashes = dict(zip(('kernel_sha256', 'initrd_sha256'),
                                  (hashlib.sha256(p).hexdigest() for p in payloads)))
        for name, operation in (
            ('write', lambda: os.pwrite(fd, b'X', 4096)),
            ('shrink', lambda: os.ftruncate(fd, 0)),
            ('grow', lambda: os.ftruncate(fd, len(authenticated_boot) + 1)),
            ('shared writable mapping', lambda: mmap.mmap(fd, 4096, access=mmap.ACCESS_WRITE)),
        ):
            try:
                operation()
            except OSError as exc:
                assert exc.errno == errno.EPERM, (name, exc)
            else:
                raise AssertionError('Seal allowed ' + name)
            record('sealed verified buffer refuses ' + name, phase='handoff', vm_started=False)
        (root / 'boot_a.img').write_bytes(b'overwritten before extraction')
        assert handoff['checked_boot'](fd) == authenticated_boot
        assert handoff['boot_parts'](handoff['checked_boot'](fd), vm['BASE_CMDLINE']) == payloads
        record('source overwritten before extraction retains verified payloads', phase='handoff', vm_started=False)
    unsealed = os.memfd_create('unsealed-negative-fixture', os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
    try:
        os.ftruncate(unsealed, len(authenticated_boot))
        try:
            handoff['checked_boot'](unsealed)
        except ValueError as exc:
            assert str(exc) == 'Unsealed boot buffer'
        else:
            raise AssertionError('Accepted unsealed boot buffer')
    finally:
        os.close(unsealed)
    record('consumer refuses unsealed boot buffer', phase='handoff', vm_started=False)
    for name, payload in zip(('kernel', 'initrd'), payloads):
        with handoff['sealed_payload'](payload, name) as fd:
            assert fcntl.fcntl(fd, fcntl.F_GET_SEALS) & handoff['SEALS'] == handoff['SEALS']
            assert os.pread(fd, len(payload), 0) == payload
            try:
                os.pwrite(fd, b'X', 0)
            except OSError as exc:
                assert exc.errno == errno.EPERM
            else:
                raise AssertionError('Writable extracted payload')
        record('extracted ' + name + ' remains sealed', phase='handoff', vm_started=False)
    for name, offset, value in (('oversized kernel', 8, 0xffffffff),
                                ('secondary payload', 24, 1),
                                ('unexpected command line', 64, 0)):
        altered = bytearray(authenticated_boot)
        struct.pack_into('<I', altered, offset, value)
        try:
            handoff['boot_parts'](altered, vm['BASE_CMDLINE'])
        except ValueError:
            pass
        else:
            raise AssertionError('Parser accepted ' + name)
        record('parser rejects ' + name, phase='payload-parser', vm_started=False)
    try:
        handoff['boot_parts'](authenticated_boot[:1659], vm['BASE_CMDLINE'])
    except ValueError:
        pass
    else:
        raise AssertionError('Parser accepted truncated header')
    record('parser rejects truncated header', phase='payload-parser', vm_started=False)
    restore_metadata()
    # A valid signature alone must never yield an OK plan if delivery fails.
    parent, child = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
    parent.close()
    with child:
        p = subprocess.run([str(verifier), str(root), str(fixtures / 'owner.avbpubkey'),
            '42', '--handoff-fd', str(child.fileno())], capture_output=True, text=True,
            timeout=30, preexec_fn=bounded, pass_fds=(child.fileno(),))
    assert p.returncode == 1 and json.loads(p.stdout) == {'result': 'HANDOFF_FAILED'}, (p.stdout, p.stderr)
    record('closed handoff peer fails without OK plan', phase='handoff', vm_started=False)

    cases = [('signed full root', 'good', None, None),
             ('boot and root paths replaced after verification', 'good', None, None),
             ('data modified after AVB', 'good', 'data', 8192),
             ('tree modified after AVB', 'good', 'data', plan['tree_offset']),
             ('signed absent generation', 'good', 'generation', None),
             ('unsigned init override', 'generation', 'generation', None),
             ('generation shadow', 'shadow', 'shadow', None),
             ('store shadow', 'shadow-store', 'shadow', None),
             ('store parent shadow', 'shadow-nix', 'shadow', None),
             ('missing writable state', 'state', 'state', None)]
    for name, mode, rejection, offset in cases:
        restore_metadata('absent-generation.img' if name == 'signed absent generation' else 'vbmeta_a.img')
        with verified() as (authenticated, boot_fd):
            # Every launch consumes that invocation's actual verified buffer.
            payloads = handoff['boot_parts'](handoff['checked_boot'](boot_fd), vm['BASE_CMDLINE'])
            generation = authenticated['generation']
            if mode == 'generation':
                generation = '/nix/store/' + '0' * 32 + '-absent/init'
            if offset is not None:
                flip(stage2, offset)
            try:
                with handoff['sealed_payload'](payloads[0], 'verified-kernel') as kfd, \
                     handoff['sealed_payload'](payloads[1], 'verified-initrd') as ifd:
                    dfd = os.open(stage2, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
                    try:
                        # Deterministically replace both source names after verification
                        # and pinning. QEMU must still boot using inherited descriptors.
                        replaced = name == 'boot and root paths replaced after verification'
                        if replaced:
                            (root / 'boot_a.img').write_bytes(b'not a boot image')
                            stage2.rename(held)
                            stage2.write_bytes(b'not a root image')
                        proof = vm['boot'](f'/proc/self/fd/{dfd}', f'/proc/self/fd/{kfd}',
                            f'/proc/self/fd/{ifd}', generation, authenticated['root_hash'],
                            authenticated['data_bytes'] // 4096, mode, rejection,
                            pass_fds=(dfd, kfd, ifd))
                    finally:
                        os.close(dfd)
                        if held.exists():
                            stage2.unlink()
                            held.rename(stage2)
            finally:
                if offset is not None:
                    flip(stage2, offset)
            if proof:
                assert proof['generation'] + '/init' == authenticated['generation']
            record(name, phase='guest', avb_accepted=True, vm_started=True,
                   sealed_boot_handoff=True, rejection=rejection, proof=proof)

assert not root.exists()
assert set(os.listdir('/proc/self/fd')) == initial_fds
print(json.dumps(dict(passed=True, tests=len(results), results=results,
    avb_to_complete_nixos=True, sealed_boot_handoff=True, boot_payloads=payload_hashes, fixtures_removed=True,
    descriptors_closed=True,
    modeled_rollback=True, hardware_boot_trust=False, complete_phone_generation=False,
    real_encryption=False, assertions_enabled=__debug__)), flush=True)

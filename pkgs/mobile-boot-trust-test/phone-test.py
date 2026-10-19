"""Native userspace envelope test. Does not boot, mount, flash or release keys."""
import errno
import fcntl
import hashlib
import json
import os
from pathlib import Path
import platform
import resource
import runpy
import shutil
import struct
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled')
assert len(sys.argv) == 6
verifier, small_verifier, handoff_path, parser_path, fixture_path = sys.argv[1:]
handoff = runpy.run_path(handoff_path)
parser = runpy.run_path(parser_path)['parts']
fixtures = Path(fixture_path)
inventory = json.loads((fixtures / 'inventory.json').read_text())
assert inventory['root_stub'] and inventory['private_keys_removed'] and inventory['aosp_unpacker_matches']
assert inventory['compatible'] == ['oneplus,instantnoodle', 'qcom,kona', 'qcom,sm8250']
assert platform.machine() in ('x86_64', 'aarch64')
limit = 96 * 1024**2
results = []
initial_fds = set(os.listdir('/proc/self/fd'))


def record(name, **fields):
    result = dict(case=name, passed=True, **fields)
    results.append(result)
    print(json.dumps(result), flush=True)


def bounded():
    resource.setrlimit(resource.RLIMIT_AS, (256 * 1024**2, 256 * 1024**2))


with tempfile.TemporaryDirectory(prefix='mobile-phone-boot-', dir='/dev/shm') as scratch:
    root = Path(scratch)
    root.chmod(0o700)
    assert shutil.disk_usage(root).free >= 512 * 1024**2
    names = ('boot_a.img', 'vbmeta_a.img', 'stage2_a.img')
    for name in names:
        shutil.copyfile(fixtures / name, root / name)

    def checked(*, binary=verifier, key='owner.avbpubkey', floor=42):
        return handoff['verify_boot']([binary, str(root), str(fixtures / key), str(floor)],
                                      bounded, boot_limit=limit)

    def reject(name, **kwargs):
        with checked(**kwargs) as (proc, fd):
            result = json.loads(proc.stdout)
            assert proc.returncode == 1 and fd is None and set(result) == {'result'}, (name, result)
            assert result['result'] != 'OK'
        record(name, result=result['result'], boot_descriptor_released=False)

    reject('default 32 MiB verifier rejects phone envelope', binary=small_verifier)
    with checked() as (proc, fd):
        assert proc.returncode == 0 and json.loads(proc.stdout)['result'] == 'OK'
        assert fcntl.fcntl(fd, fcntl.F_GET_SEALS) & handoff['SEALS'] == handoff['SEALS']
        data = handoff['checked_boot'](fd, boot_limit=limit)
        assert len(data) == inventory['boot_size'] and hashlib.sha256(data).hexdigest() == inventory['boot_sha256']
        record('phone envelope authenticated into sealed buffer', boot_size=len(data), boot_sha256=inventory['boot_sha256'])
        # Change the source AFTER libavb verification, before interpreting the
        # sealed bytes. No second read of that pathname may select a payload.
        with (root / 'boot_a.img').open('r+b') as f:
            f.seek(4096); old = f.read(1); f.seek(4096); f.write(bytes([old[0] ^ 1]))
        assert os.pread(fd, len(data), 0) == data
        parts = parser(data)
        assert parts['command_line'] == inventory['command_line']
        for name in ('kernel', 'initrd', 'dtb'):
            assert len(parts[name]) == inventory['payloads'][name]['size']
            assert hashlib.sha256(parts[name]).hexdigest() == inventory['payloads'][name]['sha256']
            with handoff['sealed_payload'](parts[name], 'phone-' + name) as payload_fd:
                try:
                    os.pwrite(payload_fd, b'X', 0)
                except OSError as error:
                    assert error.errno == errno.EPERM
                else:
                    raise AssertionError('Writable extracted payload')
                assert hashlib.sha256(os.pread(payload_fd, len(parts[name]), 0)).hexdigest() == inventory['payloads'][name]['sha256']
            record('sealed ' + name + ' matches independent AOSP unpacker')
        record('changed source cannot replace authenticated payloads')
    shutil.copyfile(fixtures / 'boot_a.img', root / 'boot_a.img')
    kernel_offset = 4096
    initrd_offset = kernel_offset + (len(parts['kernel']) + 4095) // 4096 * 4096
    dtb_offset = initrd_offset + (len(parts['initrd']) + 4095) // 4096 * 4096
    for name, offset in [('kernel', kernel_offset), ('initrd', initrd_offset),
                         ('dtb', dtb_offset), ('command line', 64)]:
        with (root / 'boot_a.img').open('r+b') as f:
            f.seek(offset); old = f.read(1); f.seek(offset); f.write(bytes([old[0] ^ 1]))
        reject('tampered ' + name + ' releases no boot buffer')
        with (root / 'boot_a.img').open('r+b') as f:
            f.seek(offset); f.write(old)
    reject('wrong owner releases no boot buffer', key='wrong.avbpubkey')
    reject('rollback floor rejects old envelope', floor=43)
    for name, size in [('boot_a.img', limit + 1), ('vbmeta_a.img', 32 * 1024**2 + 1)]:
        with (root / name).open('r+b') as f:
            f.truncate(size)
        reject('oversized ' + name + ' rejected before handoff')
        shutil.copyfile(fixtures / name, root / name)
    (root / 'boot_a.img').unlink()
    reject('missing boot releases no descriptor')
    shutil.copyfile(fixtures / 'boot_a.img', root / 'boot_a.img')

    # Geometry/format rejection independent of signatures. These altered
    # buffers model unsupported content from an otherwise trusted signer.
    def bad(name, mutate):
        changed = bytearray(data)
        mutate(changed)
        try:
            parser(changed)
        except ValueError:
            pass
        else:
            raise AssertionError('Accepted invalid envelope: ' + name)
        record('parser rejects ' + name)

    for name, offset, value in [('header version', 40, 3), ('page size', 36, 2048),
                                ('header size', 1644, 1659), ('empty kernel', 8, 0),
                                ('overflowing kernel', 8, 0xffffffff), ('second stage', 24, 4096),
                                ('recovery image', 1632, 4096), ('empty DTB', 1648, 0)]:
        bad(name, lambda b, o=offset, v=value: struct.pack_into('<I', b, o, v))
    bad('truncated DTB', lambda b: b.__delitem__(slice(dtb_offset + 20, None)))
    bad('hidden command line bytes', lambda b: b.__setitem__(575, 65))
    bad('control character in command line', lambda b: b.__setitem__(64, 10))
    bad('invalid FDT extent', lambda b: struct.pack_into('>I', b, dtb_offset + 4, 0xffffffff))
    bad('unexpected trailing bytes', lambda b: b.extend(b'\0' * 4096))
assert not root.exists()
assert set(os.listdir('/proc/self/fd')) == initial_fds
print(json.dumps(dict(passed=True, tests=len(results), results=results,
    architecture=platform.machine(), boot_sha256=inventory['boot_sha256'],
    boot_size=inventory['boot_size'], verifier_address_limit=256 * 1024**2,
    child_peak_rss_kib=resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss,
    descriptors_closed=True, fixtures_removed=True, root_stub=True,
    hardware_boot_trust=False, running_boot_authenticated=False,
    executed_payloads=False, phone_encryption=False)), flush=True)

"""Bounded userspace tests of signed phone-boot plus full-root decisions."""
import hashlib
import json
from pathlib import Path
import platform
import resource
import shutil
import struct
import subprocess
import sys
import tempfile

assert __debug__
verifier, verity, public, inventory = sys.argv[1:]
inventory = json.loads(Path(inventory).read_text())
assert hashlib.sha256(Path(public).read_bytes()).hexdigest() == inventory['public_sha256']
results = []

def record(name):
    results.append(name)
    print(json.dumps(dict(case=name, passed=True)), flush=True)

def bound():
    resource.setrlimit(resource.RLIMIT_AS, (256 * 1024**2, 256 * 1024**2))

with tempfile.TemporaryDirectory(prefix='mobile-signed-root-', dir='/dev/shm') as scratch:
    scratch = Path(scratch)
    boot = scratch / 'boot_a.img'
    metadata = scratch / 'vbmeta_a.img'
    root = scratch / 'stage2_a.img'
    shutil.copyfile(inventory['boot'], boot)
    assert hashlib.sha256(boot.read_bytes()).hexdigest() == inventory['boot_sha256']
    # Match the physical full-partition snapshot, with no footer appended.
    with boot.open('r+b') as stream:
        stream.truncate(96 * 1024**2)
    shutil.copyfile(Path(inventory['root']) / 'root.img', root)

    def use(name):
        entry = inventory['signatures'][name]
        data = Path(entry['path']).read_bytes()
        assert hashlib.sha256(data).hexdigest() == entry['sha256']
        metadata.write_bytes(data)

    def check(*, floor=42, key=public):
        p = subprocess.run([verifier, str(scratch), str(key), str(floor)],
                           capture_output=True, text=True, timeout=30, preexec_fn=bound)
        result = json.loads(p.stdout)
        return p.returncode, result

    def reject(name, **args):
        status, result = check(**args)
        assert status == 1 and set(result) == {'result'} and result['result'] != 'OK', (name, result)
        record(name)

    use('valid')
    status, plan = check()
    assert status == 0 and plan['result'] == 'OK'
    expected = inventory['manifest']
    assert plan['generation'] == expected['generation']
    assert plan['root_hash'] == expected['root_hash']
    assert plan['data_bytes'] == plan['tree_offset'] == expected['data_bytes']
    record('signed boot snapshot selects exact full-root digest and generation')

    def verify_root():
        return subprocess.run([verity, 'verify', str(root), str(root), plan['root_hash'],
            '--no-superblock', '--format=1', '--hash=sha256', '--salt=' + plan['salt'],
            '--data-block-size=4096', '--hash-block-size=4096',
            '--data-blocks=' + str(plan['data_bytes'] // 4096),
            '--hash-offset=' + str(plan['tree_offset'])], capture_output=True, timeout=60)

    p = verify_root()
    assert p.returncode == 0, p.stderr
    record('full root data and tree match the signed descriptor')
    for name in ('corrupt', 'stale', 'disabled'):
        use(name); reject(name + ' metadata publishes no plan')
    use('valid')
    reject('higher modeled rollback floor rejects', floor=43)
    wrong = bytearray(Path(public).read_bytes()); wrong[-1] ^= 1
    (scratch / 'wrong-key').write_bytes(wrong)
    reject('wrong trusted public key rejects', key=str(scratch / 'wrong-key'))
    use('absent')
    status, absent = check()
    assert status == 0 and absent['generation'] != expected['generation']
    assert absent['generation'] == '/nix/store/' + '0' * 32 + '-absent/init'
    record('signed alternate generation is not replaced by the unsigned inventory')
    use('valid')
    with boot.open('rb') as stream:
        header = stream.read(4096)
    word = lambda n: struct.unpack_from('<I', header, n)[0]
    ramdisk = 4096 + (word(8) + 4095) // 4096 * 4096
    dtb = ramdisk + (word(16) + 4095) // 4096 * 4096
    for name, offset in [('kernel', 4096), ('initrd', ramdisk), ('dtb', dtb), ('cmdline', 64)]:
        with boot.open('r+b') as stream:
            stream.seek(offset); old = stream.read(1); stream.seek(offset); stream.write(bytes([old[0] ^ 1]))
        reject('tampered boot ' + name + ' publishes no plan')
        with boot.open('r+b') as stream:
            stream.seek(offset); stream.write(old)
    for path in (boot, metadata, root):
        saved = path.with_suffix('.saved'); path.rename(saved)
        reject('missing ' + path.name + ' publishes no plan')
        path.symlink_to(saved)
        reject('symlink ' + path.name + ' publishes no plan')
        path.unlink(); saved.rename(path)
    with root.open('r+b') as stream:
        stream.seek(8192); old = stream.read(1); stream.seek(8192); stream.write(bytes([old[0] ^ 1]))
    p = verify_root()
    assert p.returncode != 0 and b'Verification failed' in p.stderr, p.stderr
    record('root corruption after metadata acceptance fails full verification')
assert not scratch.exists()
print(json.dumps(dict(passed=True, tests=len(results), cases=results,
    architecture=platform.machine(), fixtures_removed=True, executed_payloads=False,
    running_boot_authenticated=False)), flush=True)

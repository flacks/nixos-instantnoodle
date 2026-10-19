"""Root-only, native ARM test using disposable loop, verity and namespaces.

The digest comes from a trusted Nix build, not AVB or the phone bootloader.
Only trusted fixture code runs here. This is not an adversarial container sandbox.
"""
import errno
import json
import os
from pathlib import Path
import platform
import re
import shutil
import subprocess
import sys
import tempfile


def run(*args, **kwargs):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True,
                          text=True, timeout=120, **kwargs).stdout.strip()


assert __debug__ and os.geteuid() == 0 and platform.machine() == 'aarch64'
assert len(sys.argv) == 4
image, runtime, child = map(Path, sys.argv[1:])
manifest = json.loads((image / 'manifest.json').read_text())
assert re.fullmatch('[0-9a-f]{64}', manifest['root_hash'])
assert re.fullmatch(r'/nix/store/[0-9a-z]{32}-[a-zA-Z0-9._-]+/init', manifest['generation'])
assert manifest['data_bytes'] == manifest['data_blocks'] * 4096
assert 0 < manifest['data_bytes'] <= 2 * 1024**3
host_pidns = os.readlink('/proc/1/ns/pid')
host_boot = Path('/proc/sys/kernel/random/boot_id').read_text()
results = []

with tempfile.TemporaryDirectory(prefix='mobile-native-root-', dir='/dev/shm') as scratch:
    scratch = Path(scratch)
    for variant in ('good', 'generation', 'override', 'shadow-store', 'wrong-device', 'data', 'timeout'):
        name = 'mobile-native-' + str(os.getpid())
        mapper = Path('/dev/mapper') / name
        assert not mapper.exists()
        loop = None
        mapped = mounted = staged = False
        root, stage = scratch / 'root', scratch / 'stage'
        root.mkdir(); stage.mkdir()
        try:
            disk = image / 'root.img'
            if variant == 'data':
                disk = scratch / 'corrupt.img'
                shutil.copyfile(image / 'root.img', disk)
                with disk.open('r+b') as f:
                    f.seek(8192); value = f.read(1); f.seek(8192); f.write(bytes([value[0] ^ 1]))
            loop = run('losetup', '--find', '--show', '--read-only', disk)
            run('veritysetup', 'open', loop, name, loop, manifest['root_hash'],
                '--no-superblock', '--format=1', '--hash=sha256', '--salt=' + '64' * 32,
                '--data-block-size=4096', '--hash-block-size=4096',
                '--data-blocks=' + str(manifest['data_blocks']),
                '--hash-offset=' + str(manifest['data_bytes']))
            mapped = True
            # Demand-read every verified data block before executing anything.
            try:
                with mapper.open('rb', buffering=0) as f:
                    while f.read(1024**2):
                        pass
            except OSError as exc:
                if variant != 'data' or exc.errno != errno.EIO:
                    raise
                results.append(dict(case=variant, passed=True, rejected='verity data read'))
                print(json.dumps(results[-1]), flush=True)
                continue
            assert variant != 'data', 'Corrupt root was readable'
            run('mount', '-t', 'squashfs', '-o', 'ro,nodev,nosuid', mapper, root)
            mounted = True
            run('mount', '-t', 'tmpfs', '-o', 'mode=0755,size=128M,nosuid,nodev', 'tmpfs', stage)
            staged = True
            destination = stage / runtime.relative_to('/')
            destination.parent.mkdir(parents=True)
            shutil.copytree(runtime, destination, symlinks=True)
            for part in ('etc', 'usr', 'mnt', 'proc', 'sys', 'dev', 'run'):
                (stage / part).mkdir()
            (stage / 'etc/os-release').write_text('ID=mobile-native-fixture\n')
            (stage / 'old-root-only').write_text('disposable\n')
            (stage / 'host-pidns').write_text(host_pidns + '\n')
            shutil.copyfile(child, stage / 'child.mrb')
            # BusyBox switch_root requires the disposable initrd's /init.
            (stage / 'init').symlink_to('/child.mrb')
            expected = os.stat(mapper).st_rdev + (1 if variant == 'wrong-device' else 0)
            generation = manifest['generation'] if variant != 'generation' else '/nix/store/' + '0' * 32 + '-absent/init'
            command = ['systemd-nspawn', '--quiet', '--settings=no', '--register=no', '--keep-unit',
                '--kill-signal=KILL',
                '--machine=' + name, '--directory=' + str(stage), '--private-network',
                '--resolv-conf=off', '--timezone=off', '--link-journal=no', '--console=read-only',
                '--bind-ro=' + str(root) + ':/mnt',
                '--bind-ro=' + str(mapper) + ':/dev/mapper/mobile-root-fixture',
                '--bind-ro=' + str(stage / 'host-pidns') + ':/run/mobile-host-pidns',
                '--setenv=PATH=' + str(runtime / 'bin'),
                '--setenv=LD_LIBRARY_PATH=' + str(runtime / 'lib'),
                '--setenv=MOBILE_FIXTURE_ROOT_DEVICE=' + str(expected),
                '--setenv=ENV=/old-root-only', '--setenv=BASH_ENV=/old-root-only',
                str(runtime / 'bin/loader'), '/child.mrb', generation, variant]
            timed_out = False
            with subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  text=True) as process:
                try:
                    output, _ = process.communicate(timeout=3 if variant == 'timeout' else 90)
                except subprocess.TimeoutExpired:
                    # Let nspawn kill its namespace PID 1 and reap all children
                    # before releasing the image. The outer transient service
                    # supplies a second, independent runtime/cgroup bound.
                    timed_out = True
                    process.terminate()
                    try:
                        output, _ = process.communicate(timeout=10)
                    except subprocess.TimeoutExpired:
                        process.kill()
                        process.communicate(timeout=5)
                        raise RuntimeError('nspawn did not cleanly stop its payload')
                returncode = process.returncode
            if variant == 'timeout':
                assert timed_out and 'MOBILE_SWITCHROOT_WAIT: disposable hang' in output, output[-12000:]
                assert 'MOBILE_SWITCHROOT_HANDOFF:' not in output and 'MOBILE_ROOT_PROOF:' not in output
                results.append(dict(case=variant, passed=True, rejected='bounded timeout'))
                print(json.dumps(results[-1]), flush=True)
                continue
            assert not timed_out, output[-16000:]
            # Keep diagnostic logs transient; successful reports contain only proofs.
            if variant == 'good':
                root_proofs = re.findall(r'MOBILE_ROOT_PROOF: (\{[^\r\n]+\})', output)
                proofs = re.findall(r'MOBILE_SWITCHROOT_PROOF: (\{[^\r\n]+\})', output)
                assert returncode == 0 and len(proofs) == len(root_proofs) == 1, (returncode, output[-16000:])
                assert not re.search(r'Activation script snippet .+ failed', output), output[-16000:]
                proof, root_proof = json.loads(proofs[0]), json.loads(root_proofs[0])
                assert proof['passed'] and root_proof['passed']
                assert root_proof['generation'] + '/init' == manifest['generation']
                results.append(dict(case=variant, passed=True, proof=proof, root=root_proof))
            else:
                reason = {'generation': 'generation mismatch', 'override': 'init override',
                          'shadow-store': 'executable root check rejected',
                          'wrong-device': 'executable root check rejected'}[variant]
                assert returncode != 0 and 'MOBILE_SWITCHROOT_REJECT: ' + reason in output, output[-12000:]
                assert 'MOBILE_SWITCHROOT_HANDOFF:' not in output and 'MOBILE_ROOT_PROOF:' not in output
                results.append(dict(case=variant, passed=True, rejected=reason))
            print(json.dumps(results[-1]), flush=True)
        finally:
            if staged:
                run('umount', stage)
            if mounted:
                run('umount', root)
            if mapped:
                run('veritysetup', 'close', name)
            if loop:
                run('losetup', '--detach', loop)
            assert not mapper.exists()
            root.rmdir(); stage.rmdir()
            if (scratch / 'corrupt.img').exists():
                (scratch / 'corrupt.img').unlink()
assert Path('/proc/sys/kernel/random/boot_id').read_text() == host_boot
assert os.readlink('/proc/1/ns/pid') == host_pidns
print(json.dumps(dict(passed=True, tests=len(results), results=results,
    architecture=platform.machine(), native=True, cleanup=True, host_boot_unchanged=True,
    kernel_build=False, complete_phone_generation=False, hardware_boot_trust=False,
    real_encryption=False)), flush=True)

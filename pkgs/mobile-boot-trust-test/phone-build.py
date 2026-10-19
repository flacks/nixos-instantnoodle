"""Public signatures around an actual phone boot image; no phone-root claim."""
import hashlib
import json
from pathlib import Path
import runpy
import shutil
import subprocess
import sys
import tempfile

out, boot, parser = map(Path, sys.argv[1:])
out.mkdir()
data = boot.read_bytes()
parts = runpy.run_path(str(parser))['parts'](data)
assert 32 * 1024**2 < len(data) < 96 * 1024**2 - 65536
def run(*args):
    return subprocess.run([str(a) for a in args], check=True, capture_output=True, timeout=120)

with tempfile.TemporaryDirectory(prefix='mobile-phone-key-', dir='/dev/shm') as scratch:
    root = Path(scratch)
    for name in ('owner', 'wrong'):
        key = root / (name + '.pem')
        run('openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:4096', '-out', key)
        key.chmod(0o600)
        run('avbtool', 'extract_public_key', '--key', key, '--output', out / (name + '.avbpubkey'))
    shutil.copyfile(boot, out / 'boot_a.img')
    run('avbtool', 'add_hash_footer', '--image', out / 'boot_a.img', '--partition_name', 'boot',
        '--partition_size', 96 * 1024**2, '--hash_algorithm', 'sha256', '--salt', '65' * 32,
        '--output_vbmeta_image', root / 'boot.vbmeta')
    # A small, deliberately non-executable root stub satisfies the existing
    # adapter's descriptor policy. It is never mounted or presented as the OS.
    (out / 'stage2_a.img').write_bytes(b'\0' * (128 * 1024))
    run('avbtool', 'add_hashtree_footer', '--image', out / 'stage2_a.img', '--partition_name', 'stage2',
        '--partition_size', 4 * 1024**2, '--hash_algorithm', 'sha256', '--salt', '65' * 32,
        '--do_not_generate_fec', '--do_not_append_vbmeta_image', '--output_vbmeta_image', root / 'stage2.vbmeta')
    run('avbtool', 'make_vbmeta_image', '--output', out / 'vbmeta_a.img', '--algorithm', 'SHA256_RSA4096',
        '--key', root / 'owner.pem', '--rollback_index', 42,
        '--prop', 'mobile.nixos.generation:/nix/store/' + '0' * 32 + '-phone-envelope-fixture/init',
        '--include_descriptors_from_image', root / 'boot.vbmeta', '--include_descriptors_from_image', root / 'stage2.vbmeta')
    # Independent AOSP unpacker cross-check; none of these payloads is executed.
    run('unpack_bootimg', '--boot_img', boot, '--out', root / 'unpacked')
    for name, filename in [('kernel', 'kernel'), ('initrd', 'ramdisk'), ('dtb', 'dtb')]:
        assert (root / 'unpacked' / filename).read_bytes() == parts[name]
    compatible = run('fdtget', root / 'unpacked/dtb', '/', 'compatible').stdout.decode().strip().split()
    assert compatible == ['oneplus,instantnoodle', 'qcom,kona', 'qcom,sm8250']
assert not root.exists()
(out / 'inventory.json').write_text(json.dumps(dict(
    source_boot=str(boot), boot_size=len(data), boot_sha256=hashlib.sha256(data).hexdigest(),
    command_line=parts['command_line'], compatible=compatible,
    payloads={name:dict(size=len(parts[name]), sha256=hashlib.sha256(parts[name]).hexdigest())
              for name in ('kernel', 'initrd', 'dtb')},
    aosp_unpacker_matches=True, private_keys_removed=True, root_stub=True,
    hardware_boot_trust=False, executed_payloads=False), indent=2) + '\n')

"""Build public AVB fixtures around the actual VM kernel/initrd and full root."""
import hashlib
import json
import os
from pathlib import Path
import runpy
import shutil
import struct
import subprocess
import sys
import tempfile

out, root, kernel, initrd = map(Path, sys.argv[1:5])
base_cmdline = runpy.run_path(sys.argv[5])['BASE_CMDLINE']
manifest = json.loads((root / 'manifest.json').read_text())
shared_owner = os.environ.get('MOBILE_FIXTURE_OWNER_KEY')
rollback_index = int(os.environ.get('MOBILE_FIXTURE_ROLLBACK_INDEX', '42'))
assert 0 <= rollback_index < 2**64
out.mkdir()

def run(*args):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, (args[0], p.returncode, p.stderr[-4000:])

stage2 = out / 'stage2_a.img'
shutil.copyfile(root / 'root.img', stage2)
with stage2.open('r+b') as f:
    f.truncate(manifest['data_bytes'])
run('avbtool', 'add_hashtree_footer', '--image', stage2, '--partition_name', 'stage2',
    '--partition_size', manifest['data_bytes'] + 128 * 1024**2,
    '--hash_algorithm', 'sha256', '--salt', '64' * 32, '--do_not_generate_fec',
    '--output_vbmeta_image', 'stage2.vbmeta', '--do_not_append_vbmeta_image')
# AVB and cryptsetup must describe exactly the same already-tested root/tree.
assert hashlib.file_digest(stage2.open('rb'), 'sha256').digest() == hashlib.file_digest((root / 'root.img').open('rb'), 'sha256').digest()
# Header v2 requires a nonempty DTB field. This explicit marker is signed but
# never passed to x86 QEMU; this envelope is not an installable phone image.
Path('unused-dtb').write_bytes(b'X86 VM FIXTURE: NO DEVICE TREE\n')
run('mkbootimg', '--header_version', '2', '--pagesize', '4096', '--kernel', kernel,
    '--ramdisk', initrd, '--dtb', 'unused-dtb', '--cmdline', base_cmdline,
    '--output', out / 'boot_a.img')
run('avbtool', 'add_hash_footer', '--image', out / 'boot_a.img', '--partition_name', 'boot',
    '--partition_size', 32 * 1024**2, '--hash_algorithm', 'sha256', '--salt', '64' * 32,
    '--output_vbmeta_image', 'boot.vbmeta')
with tempfile.TemporaryDirectory(prefix='mobile-root-avb-key-', dir='/dev/shm') as scratch:
    scratch = Path(scratch)
    for owner in ('owner', 'wrong'):
        key = scratch / (owner + '.pem')
        if owner == 'owner' and shared_owner:
            shutil.copyfile(shared_owner, key)
        else:
            run('openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt', 'rsa_keygen_bits:4096', '-out', key)
        os.chmod(key, 0o600)
        run('avbtool', 'extract_public_key', '--key', key, '--output', out / (owner + '.avbpubkey'))

    def sign(name, *, generation=manifest['generation'], owner='owner', flags=0, tree='stage2.vbmeta'):
        run('avbtool', 'make_vbmeta_image', '--output', out / name,
            '--algorithm', 'SHA256_RSA4096', '--key', scratch / (owner + '.pem'),
            '--rollback_index', rollback_index, '--flags', flags,
            '--prop', 'mobile.nixos.generation:' + generation,
            '--include_descriptors_from_image', 'boot.vbmeta',
            '--include_descriptors_from_image', tree)

    sign('vbmeta_a.img')
    sign('wrong-signer.img', owner='wrong')
    sign('absent-generation.img', generation='/nix/store/' + '0' * 32 + '-absent/init')
    for flags in (1, 2, 3):
        sign(f'disabled-{flags}.img', flags=flags)
    raw = bytearray(Path('stage2.vbmeta').read_bytes())
    auth_size = struct.unpack_from('>Q', raw, 12)[0]
    offset, size = struct.unpack_from('>QQ', raw, 96)
    descriptor = 256 + auth_size + offset
    assert struct.unpack_from('>Q', raw, descriptor)[0] == 1  # AVB hashtree tag
    assert size >= 180 and struct.unpack_from('>Q', raw, descriptor + 20)[0] == manifest['data_bytes']
    for name, fields in (
        ('misplaced-tree', {28: manifest['data_bytes'] + 4096}),
        ('overflow-tree', {20: 2**64 - 4096, 28: 2**64 - 4096, 36: 8192}),
        ('truncated-tree-description', {36: stage2.stat().st_size}),
    ):
        altered = bytearray(raw)
        for field, value in fields.items():
            struct.pack_into('>Q', altered, descriptor + field, value)
        Path('altered.vbmeta').write_bytes(altered)
        sign(name + '.img', tree='altered.vbmeta')
assert not scratch.exists()
# Inventory is diagnostic; the runner takes its boot plan only from libavb.
(out / 'inventory.json').write_text(json.dumps(dict(
    source_generation=manifest['generation'], data_bytes=manifest['data_bytes'],
    kernel_sha256=hashlib.file_digest(kernel.open('rb'), 'sha256').hexdigest(),
    initrd_sha256=hashlib.file_digest(initrd.open('rb'), 'sha256').hexdigest(),
    rollback_index=rollback_index,
    private_keys_removed=True, hardware_boot_trust=False), indent=2) + '\n')

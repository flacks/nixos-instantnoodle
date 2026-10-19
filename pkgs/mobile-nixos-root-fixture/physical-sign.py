"""Sign a finished diagnostic boot and root with a caller-owned RAM-only key.

Only detached public metadata is written at the output prefix. This is not
owner enrollment; the initrd must already contain the matching public key.
"""
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

boot, root, key, public, prefix = map(Path, sys.argv[1:])
manifest = json.loads((root / 'manifest.json').read_text())
assert boot.is_file() and 32 * 1024**2 < boot.stat().st_size < 96 * 1024**2 - 65536
assert key.is_file() and key.resolve().is_relative_to('/dev/shm')
assert public.stat().st_size == 1032

def run(*args):
    p = subprocess.run([str(a) for a in args], capture_output=True, text=True, timeout=120)
    assert p.returncode == 0, (args[0], p.returncode, p.stderr[-2000:])

def digest(path):
    with path.open('rb') as stream:
        return hashlib.file_digest(stream, 'sha256').hexdigest()

outputs = {}
with tempfile.TemporaryDirectory(prefix='mobile-physical-sign-', dir='/dev/shm') as scratch:
    scratch = Path(scratch)
    run('avbtool', 'extract_public_key', '--key', key, '--output', scratch / 'public')
    assert (scratch / 'public').read_bytes() == public.read_bytes()
    shutil.copyfile(boot, scratch / 'boot.img')
    run('avbtool', 'add_hash_footer', '--image', scratch / 'boot.img',
        '--partition_name', 'boot', '--partition_size', 96 * 1024**2,
        '--hash_algorithm', 'sha256', '--salt', '64' * 32,
        '--output_vbmeta_image', scratch / 'boot.vbmeta', '--do_not_append_vbmeta_image')
    shutil.copyfile(root / 'root.img', scratch / 'root.img')
    with (scratch / 'root.img').open('r+b') as stream:
        stream.truncate(manifest['data_bytes'])
    run('avbtool', 'add_hashtree_footer', '--image', scratch / 'root.img',
        '--partition_name', 'stage2', '--partition_size', manifest['data_bytes'] + 128 * 1024**2,
        '--hash_algorithm', 'sha256', '--salt', '64' * 32, '--do_not_generate_fec',
        '--output_vbmeta_image', scratch / 'root.vbmeta', '--do_not_append_vbmeta_image')
    assert digest(scratch / 'root.img') == digest(root / 'root.img')
    for name, generation, index, flags in (
        ('valid', manifest['generation'], 42, 0),
        ('absent', '/nix/store/' + '0' * 32 + '-absent/init', 42, 0),
        ('stale', manifest['generation'], 41, 0),
        ('disabled', manifest['generation'], 42, 2),
    ):
        output = Path(str(prefix) + '-' + name + '.vbmeta')
        run('avbtool', 'make_vbmeta_image', '--output', output,
            '--algorithm', 'SHA256_RSA4096', '--key', key,
            '--rollback_index', index, '--flags', flags,
            '--prop', 'mobile.nixos.generation:' + generation,
            '--include_descriptors_from_image', scratch / 'boot.vbmeta',
            '--include_descriptors_from_image', scratch / 'root.vbmeta')
        outputs[name] = dict(path=str(output), sha256=digest(output))
    bad = bytearray(Path(outputs['valid']['path']).read_bytes())
    bad[256] ^= 1
    output = Path(str(prefix) + '-corrupt.vbmeta')
    output.write_bytes(bad)
    outputs['corrupt'] = dict(path=str(output), sha256=digest(output))
assert not scratch.exists()
Path(str(prefix) + '-inventory.json').write_text(json.dumps(dict(
    boot=str(boot), boot_sha256=digest(boot), root=str(root), public=str(public),
    public_sha256=digest(public), signatures=outputs, manifest=manifest,
    running_boot_authenticated=False, private_key_in_output=False), indent=2) + '\n')
print('Detached signed boot/root metadata generated; no signing key in outputs')

"""Build a complete disposable NixOS closure with a trusted test root digest."""
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

out = Path(sys.argv[1]); out.mkdir()
tree = Path('root'); tree.mkdir()
for line in (Path(os.environ['closure']) / 'store-paths').read_text().splitlines():
    path = Path(line); target = tree / path.relative_to('/')
    target.parent.mkdir(parents=True, exist_ok=True)
    if path.is_dir():
        shutil.copytree(path, target, symlinks=True)
    else:
        shutil.copyfile(path, target, follow_symlinks=False)
for part in ('etc', 'var', 'tmp', 'bin', 'usr', 'home', 'root', 'lib', 'srv', 'nix/var', 'run', 'proc', 'sys', 'dev'):
    (tree / part).mkdir(exist_ok=True)
generation = os.environ['fixtureSystem'] + '/init'
assert re.fullmatch(r'/nix/store/[0-9a-z]{32}-[^/]+/init', generation)
assert (tree / generation.lstrip('/')).is_file()
(tree / 'mobile-root-generation').write_text(generation + '\n')
image = out / 'root.img'
subprocess.run(['mksquashfs', str(tree), str(image), '-noappend', '-all-root',
                '-no-xattrs', '-processors', '2', '-mem', '128M', '-comp', 'gzip', '-no-progress'], check=True)
size = image.stat().st_size
assert 0 < size <= 2 * 1024**3 and size % 4096 == 0
result = subprocess.run(['veritysetup', 'format', str(image), str(image),
    '--no-superblock', '--format=1', '--hash=sha256', '--salt=' + '64' * 32,
    '--data-block-size=4096', '--hash-block-size=4096', '--data-blocks=' + str(size // 4096),
    '--hash-offset=' + str(size)], check=True, capture_output=True, text=True)
root_hash = re.search(r'^Root hash:\s+([0-9a-f]{64})$', result.stdout, re.M)
assert root_hash, result.stdout
(out / 'manifest.json').write_text(json.dumps(dict(generation=generation,
    root_hash=root_hash.group(1), data_blocks=size // 4096, data_bytes=size,
    root_digest_source='trusted Nix build output; no AVB or hardware policy'), indent=2) + '\n')

"""Native x86 VM layout test; only a disposable read-only disk is attached."""
import json
import os
from pathlib import Path
import platform
import re
import shutil
import runpy
import sys
import tempfile

if not __debug__:
    raise RuntimeError('Fixture assertions must stay enabled; use the package launcher')
assert len(sys.argv) == 5 and platform.machine() == 'x86_64'
assert os.access('/dev/kvm', os.R_OK | os.W_OK)
image, kernel, initrd = map(Path, sys.argv[1:4])
boot = runpy.run_path(sys.argv[4])['boot']
manifest = json.loads((image / 'manifest.json').read_text())
assert re.fullmatch('[0-9a-f]{64}', manifest['root_hash'])
assert re.fullmatch(r'/nix/store/[0-9a-z]{32}-[^/]+/init', manifest['generation'])
assert 0 < manifest['data_blocks'] < 1000000
results = []
with tempfile.TemporaryDirectory(prefix='mobile-nixos-root-', dir='/dev/shm') as tmp:
    tmp = Path(tmp)
    for case, reject in [('good', None), ('data', 'data'), ('generation', 'generation'),
                         ('shadow', 'shadow'), ('shadow-store', 'shadow'),
                         ('shadow-nix', 'shadow'), ('state', 'state')]:
        disk = image / 'root.img'
        if case == 'data':
            disk = tmp / 'corrupt.img'
            shutil.copyfile(image / 'root.img', disk)
            with disk.open('r+b') as f:
                f.seek(8192); value = f.read(1); f.seek(8192); f.write(bytes([value[0] ^ 1]))
        mode = 'good' if case == 'data' else case
        generation = manifest['generation'] if case != 'generation' else '/nix/store/00000000000000000000000000000000-absent/init'
        proof = boot(disk, kernel, initrd, generation, manifest['root_hash'],
                     manifest['data_blocks'], mode, reject)
        results.append(dict(case=case, passed=True, rejection=reject,
                            proof=proof))
        print(json.dumps(results[-1]), flush=True)
print(json.dumps(dict(passed=True, tests=len(results), results=results,
                     assertions_enabled=__debug__,
                     platform='x86_64 KVM', complete_phone_generation=False,
                     hardware_boot_trust=False, real_encryption=False)), flush=True)

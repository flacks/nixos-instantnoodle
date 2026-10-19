"""Sign two actual NixOS generations with one disposable owner key."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

out, builder, vm, kernel, root_a, initrd_a, root_b, initrd_b = map(Path, sys.argv[1:])
out.mkdir()
with tempfile.TemporaryDirectory(prefix='mobile-update-key-', dir='/dev/shm') as scratch:
    key = Path(scratch) / 'owner.pem'
    subprocess.run(['openssl', 'genpkey', '-algorithm', 'RSA', '-pkeyopt',
                    'rsa_keygen_bits:4096', '-out', str(key)], check=True, capture_output=True)
    key.chmod(0o600)
    for name, root, initrd, index in [('a', root_a, initrd_a, 42), ('b', root_b, initrd_b, 43)]:
        subprocess.run([sys.executable, '-I', str(builder), str(out / name), str(root),
                        str(kernel), str(initrd), str(vm)], check=True,
                       env=os.environ | {'MOBILE_FIXTURE_OWNER_KEY': str(key),
                                         'MOBILE_FIXTURE_ROLLBACK_INDEX': str(index)})
assert not Path(scratch).exists()
assert (out / 'a/owner.avbpubkey').read_bytes() == (out / 'b/owner.avbpubkey').read_bytes()
(out / 'inventory.json').write_text(json.dumps(dict(private_owner_key_removed=True,
    generations=['a', 'b'], rollback_indexes=[42, 43], hardware_boot_trust=False)) + '\n')

"""Additional proof for the native Mobile SwitchRoot namespace fixture."""
import json
import os
from pathlib import Path
import platform
import runpy
import sys

assert platform.machine() == 'aarch64'
assert Path('/run/mobile-native-handoff').read_text() == 'checked\n'
assert not Path('/old-root-only').exists()
assert not Path('/child.mrb').exists()
environment = Path('/proc/1/environ').read_bytes().split(b'\0')
for key in (b'LD_PRELOAD', b'LD_LIBRARY_PATH', b'ENV', b'BASH_ENV', b'GCONV_PATH',
            b'LOCPATH', b'GLIBC_TUNABLES'):
    assert not any(item.startswith(key + b'=') for item in environment), key
assert Path('/run/systemd/container').read_text().strip() == 'systemd-nspawn'
assert os.readlink('/proc/1/ns/pid') != Path('/run/mobile-host-pidns').read_text().strip()
runpy.run_path(sys.argv[1], run_name='__main__')
print('MOBILE_SWITCHROOT_PROOF: ' + json.dumps(dict(passed=True,
    architecture=platform.machine(), mobile_switchroot=True, old_root_absent=True,
    loader_environment_cleared=True, isolation='systemd-nspawn',
    kernel_supplied_by='native test host', hardware_boot_authenticated=False)), flush=True)

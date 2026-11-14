"""Check the generated sandbox against a synthetic charger on a dev host.

Run as root with a built helper package, contract JSON and a new result path.
This refuses hosts with a real target charger. Author: Jean Lucas <jean@4ray.co>.
"""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import uuid

from test_policy import KernelFixture


def check(package, contract):
    if os.geteuid() != 0 or Path('/sys/class/power_supply/pm8150b-charger').exists():
        raise ValueError('root development host without a real target charger required')
    package = package.resolve()
    if not package.is_relative_to('/nix/store'):
        raise ValueError('built immutable helper package required')
    code = package / 'libexec/oneplus8-charging-policy/policy.py'
    if code.read_bytes() != Path(__file__).with_name('policy.py').read_bytes():
        raise ValueError('package and tested policy source differ')
    allowed = {
        'CapabilityBoundingSet', 'LockPersonality', 'NoNewPrivileges',
        'PrivateDevices', 'PrivateTmp', 'ProtectClock', 'ProtectControlGroups',
        'ProtectHome', 'ProtectKernelModules', 'ProtectKernelTunables',
        'ProtectSystem', 'ReadWritePaths', 'RestrictAddressFamilies',
        'RestrictNamespaces', 'RestrictRealtime', 'RestrictSUIDSGID',
        'SystemCallArchitectures', 'TimeoutStartSec', 'TimeoutStopSec', 'UMask',
    }
    ignored = {'Environment', 'ExecStart', 'ExecStop', 'RemainAfterExit', 'Restart', 'Type', 'User'}
    properties, section = [], None
    for line in contract['serviceText'].splitlines():
        if line.startswith('['):
            section = line
        elif section == '[Service]' and '=' in line:
            key, value = line.split('=', 1)
            if key in allowed:
                if key == 'ReadWritePaths' and value != '-/sys/class/power_supply/pm8150b-charger/input_current_limit':
                    raise ValueError('unexpected writable sandbox path')
                properties.extend(['--property', line])
            elif key not in ignored:
                raise ValueError(f'unchecked service property: {key}')
    with tempfile.TemporaryDirectory(prefix='charging-sandbox-', dir='/run') as temp:
        directory = Path(temp)
        fake = KernelFixture(directory / 'sys')
        (fake.root / 'fs/cgroup').mkdir(parents=True)
        for link in list(fake.root.rglob('*')):
            if link.is_symlink():
                target = link.resolve()
                link.unlink()
                link.symlink_to(os.path.relpath(target, link.parent), target_is_directory=target.is_dir())
        note = package / 'share/oneplus8-charging-policy/module-note'
        (fake.module / 'notes/.note.gnu.build-id').write_bytes(note.read_bytes())
        probe = directory / 'sandbox-probe.py'
        probe.write_text(
            'import sys\nfrom pathlib import Path\n'
            'cap=next(x.split()[1] for x in Path("/proc/self/status").read_text().splitlines() if x.startswith("CapEff:"))\n'
            'assert int(cap,16)==0, "capabilities were not dropped: "+cap\n'
            f'sys.path.insert(0,{str(code.parent)!r})\nfrom policy import main\n'
            f'assert main(["higher","--note",{str(note)!r}])==0\n'
            'try:\n Path("/sys/class/power_supply/pm8150b-charger/status").write_text("bad")\n'
            'except OSError as e:\n assert e.errno==30,e\n'
            'else:\n raise AssertionError("unrelated attribute was writable")\n'
            'print("sandbox_target_write_and_sibling_denial_verified")\n'
        )
        stored = subprocess.run(['nix-store', '--add', str(probe)], check=True, capture_output=True, text=True).stdout.strip()
        for name, target in [('probe-root', stored), ('package-root', str(package))]:
            subprocess.run(['nix-store', '--add-root', str(directory / name), '--realise', target],
                           check=True, capture_output=True)
        unit = 'charging-policy-sandbox-' + uuid.uuid4().hex
        command = ['systemd-run', '--quiet', '--wait', '--pipe', '--collect', '--unit', unit,
                   '--service-type=oneshot', '--property',
                   f'BindReadOnlyPaths={fake.root}:/sys /proc/1/root/sys/fs/cgroup:/sys/fs/cgroup',
                   *properties, str(Path(sys.executable).resolve()), stored]
        try:
            completed = subprocess.run(command, capture_output=True, text=True, timeout=45)
        finally:
            subprocess.run(['systemctl', 'stop', unit], capture_output=True, timeout=20)
        return {
            'passed': completed.returncode == 0
                and (fake.supply / 'input_current_limit').read_bytes() == b'1800000\n'
                and (fake.supply / 'status').read_bytes() == b'Charging\n',
            'unit': unit,
            'exit_code': completed.returncode,
            'synthetic_charger_only': True,
            'host_cgroups_read_only': True,
            'scope': 'Host sandbox and packaged Python source; not ARM interpretation, udev coldplug or phone qualification',
            'properties': properties,
            'stdout': completed.stdout,
            'stderr': completed.stderr,
        }


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--package', type=Path, required=True)
    parser.add_argument('--contract', type=Path, required=True)
    parser.add_argument('--result', type=Path, required=True)
    args = parser.parse_args()
    result = check(args.package, json.loads(args.contract.read_text()))
    with args.result.open('x') as stream:
        stream.write(json.dumps(result, indent=2) + '\n')
    print(json.dumps({'passed': result['passed'], 'exit_code': result['exit_code'], 'synthetic_charger_only': True}))
    raise SystemExit(0 if result['passed'] else 1)

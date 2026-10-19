"""Provision private OnePlus 8 sensor state from the owner's saved archives.

No calibration enters a Nix derivation. Runtime services consume a checked,
read-only copy and never mount or write the Android persist partition.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import socket
import stat
import tarfile


def archive_files(path):
    result = {}
    total = 0
    with tarfile.open(path, 'r:gz') as archive:
        members = archive.getmembers()
        if len(members) > 8192:
            raise ValueError('Too many archive entries')
        seen = set()
        for member in members:
            name = PurePosixPath(member.name)
            if (name.is_absolute() or '..' in name.parts or not name.parts
                    or str(name) != member.name.rstrip('/') or str(name) in seen):
                raise ValueError('Unsafe or duplicate archive path')
            seen.add(str(name))
            if member.isdir():
                continue
            if not member.isfile() or member.size > 1024 * 1024:
                raise ValueError('Only bounded regular sensor files are accepted')
            total += member.size
            if total > 16 * 1024 * 1024:
                raise ValueError('Sensor archive exceeds size limit')
            data = archive.extractfile(member).read()
            if len(data) != member.size:
                raise ValueError('Truncated archive member')
            result[str(name)] = data
    return result


def input_files(registry_archive, config_archive):
    registry = archive_files(registry_archive)
    config = archive_files(config_archive)
    if not registry or any(not n.startswith('registry/') or len(PurePosixPath(n).parts) != 2 for n in registry):
        raise ValueError('Registry archive must contain only registry files')
    result = {'sensors/' + n: data for n, data in registry.items()}
    for name, source in [('sns_reg.conf', 'vendor-sensors/sns_reg_config'),
                         ('sns_reg_version', 'sns_reg_version'), ('cali_coe', 'cali_coe')]:
        result['sensors/' + name] = config[source]
    return result


def private_directory(path):
    st = path.lstat()
    if not stat.S_ISDIR(st.st_mode) or st.st_uid != 0 or st.st_mode & 0o077:
        raise ValueError('Sensor state directory must be a private root-owned directory')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('registry_archive', type=Path)
    parser.add_argument('configuration_archive', type=Path)
    parser.add_argument('--directory', type=Path, default=Path('/var/lib/oneplus8-sensors'))
    args = parser.parse_args()
    if os.geteuid() != 0:
        parser.error('Run as root on the phone being provisioned')
    if b'oneplus,instantnoodle\0' not in Path('/sys/firmware/devicetree/base/compatible').read_bytes():
        parser.error('This state is for OnePlus 8 instantnoodle only')
    root = args.directory
    if not root.is_absolute():
        parser.error('State directory must be absolute')
    if root.exists() or root.is_symlink():
        private_directory(root)
        parser.error('State already exists; refuse to replace calibration')
    values = input_files(args.registry_archive, args.configuration_archive)
    os.umask(0o077)
    staging = root.with_name(root.name + '.provisioning')
    staging.mkdir(mode=0o700)
    try:
        for name, data in values.items():
            dest = staging / 'root' / name
            dest.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
            with dest.open('xb') as output:
                output.write(data)
                output.flush()
                os.fsync(output.fileno())
        for name in ('config', 'odm-config'):
            (staging / 'root/sensors' / name).mkdir(mode=0o700)
        manifest = {'format': 1, 'owner': socket.gethostname(),
                    'files': {n: hashlib.sha256(data).hexdigest() for n, data in sorted(values.items())}}
        with (staging / 'manifest.json').open('x') as output:
            json.dump(manifest, output, indent=2)
            output.write('\n')
            output.flush()
            os.fsync(output.fileno())
        # The exclusive staging directory serializes provisioning invocations.
        if root.exists() or root.is_symlink():
            raise FileExistsError(root)
        staging.rename(root)
        parent = os.open(root.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(parent)
        finally:
            os.close(parent)
    finally:
        if staging.exists():
            shutil.rmtree(staging)
    print(f'Provisioned {len(values)} private sensor files for {socket.gethostname()}')


if __name__ == '__main__':
    main()

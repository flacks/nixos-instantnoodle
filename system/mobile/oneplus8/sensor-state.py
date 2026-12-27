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


def unique_fields(items):
    obj = dict(items)
    if len(obj) != len(items):
        raise ValueError('Duplicate field in sensor manifest')
    return obj


def verified_manifest(owner, values, receipt):
    if not 4 <= len(values) <= 8192:
        raise ValueError('Invalid sensor input count')
    manifest = {'format': 1, 'owner': owner,
                'files': {n: hashlib.sha256(data).hexdigest() for n, data in sorted(values.items())}}
    if receipt is not None:
        # Check the bytes we will actually write, before creating any state.
        # A trusted prior installation supplies the reference independently.
        if not stat.S_ISREG(receipt.lstat().st_mode):
            raise ValueError('Sensor manifest must be a regular file')
        limit = 4 * 1024 * 1024
        with receipt.open('rb') as source:
            data = source.read(limit + 1)
        if len(data) > limit:
            raise ValueError('Sensor manifest too large')
        saved = json.loads(data, object_pairs_hook=unique_fields)
        if saved != manifest or type(saved['format']) is not int:
            raise ValueError('Sensor manifest does not match the intended phone and inputs')
    return manifest


def private_directory(path):
    st = path.lstat()
    if not stat.S_ISDIR(st.st_mode) or st.st_uid != 0 or st.st_mode & 0o077:
        raise ValueError('Sensor state directory must be a private root-owned directory')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('registry_archive', type=Path)
    parser.add_argument('configuration_archive', type=Path)
    parser.add_argument('--directory', type=Path, default=Path('/var/lib/oneplus8-sensors'))
    parser.add_argument('--restore-manifest', type=Path,
                        help='Require the trusted manifest.json from a prior installation')
    parser.add_argument('--check-for', metavar='HOSTNAME',
                        help='Check a restore for this hostname offline without writing state')
    args = parser.parse_args()
    if args.check_for is not None:
        if not args.check_for or args.restore_manifest is None:
            parser.error('--check-for requires a hostname and --restore-manifest')
        values = input_files(args.registry_archive, args.configuration_archive)
        verified_manifest(args.check_for, values, args.restore_manifest)
        print(f'Checked {len(values)} sensor files against the saved manifest')
        return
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
    manifest = verified_manifest(socket.gethostname(), values, args.restore_manifest)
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

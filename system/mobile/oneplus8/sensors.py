"""Ordered startup and offline restoration for OnePlus 8 stock SSC sensors."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path, PurePosixPath
import shutil
import socket
import stat
import subprocess
import time

MODULE = 'oneplus8_sensor_smem'
FIRMWARE = 'oneplus8-stock-sensors/slpi.mdt'
ORIGINAL = 'qcom/sm8250/OnePlus/slpi.mbn'
SELECTOR = Path('/sys/module') / MODULE / 'parameters/configured'
RUNTIME = Path('/run/oneplus8-sensors')
STATE = RUNTIME / 'state.json'
LINK = Path('/lib/firmware/oneplus8-stock-sensors')


def read(path):
    return Path(path).read_text().strip()


def run(*args, timeout=15):
    return subprocess.run(args, check=True, capture_output=True, text=True, timeout=timeout).stdout.strip()


def save_state(data):
    pending = STATE.with_suffix('.pending')
    with pending.open('w') as stream:
        os.fchmod(stream.fileno(), 0o600)
        json.dump(data, stream)
        stream.flush()
        os.fsync(stream.fileno())
    pending.replace(STATE)


def remoteproc():
    devices = [p for p in Path('/sys/class/remoteproc').iterdir() if read(p / 'name') == 'slpi']
    if len(devices) != 1:
        raise RuntimeError('Expected exactly one SLPI remote processor')
    return devices[0]


def check_device(config):
    if os.geteuid() != 0 or socket.gethostname() != config['hostname']:
        raise RuntimeError('Sensor setup must run as root on its configured phone')
    if b'oneplus,instantnoodle\0' not in Path('/sys/firmware/devicetree/base/compatible').read_bytes():
        raise RuntimeError('This sensor configuration is for OnePlus 8 instantnoodle')
    if str(Path('/run/booted-system/kernel').resolve()) != config['kernel'] + '/Image.gz':
        raise RuntimeError('Sensor module does not match the booted kernel; reboot into the configured generation')
    if Path('/sys/module/oneplus8_sensor_smem_probe').exists():
        raise RuntimeError('A diagnostic sensor module is already loaded')


def regular_files(root, private=False):
    info = root.lstat()
    if not stat.S_ISDIR(info.st_mode) or (private and (info.st_uid != 0 or info.st_mode & 0o077)):
        raise ValueError('Sensor input root must be a private directory, without symlinks')
    result = {}
    for path in root.rglob('*'):
        info = path.lstat()
        if private and (info.st_uid != 0 or info.st_mode & 0o077):
            raise ValueError('Sensor inputs must be private and root-owned')
        if stat.S_ISDIR(info.st_mode):
            continue
        if not stat.S_ISREG(info.st_mode) or info.st_size > 1024 * 1024:
            raise ValueError('Sensor inputs must be bounded regular files, without symlinks')
        result[str(path.relative_to(root))] = hashlib.sha256(path.read_bytes()).hexdigest()
    return result


def copy_private_state(config):
    source = Path(config['stateDirectory'])
    info = source.lstat()
    if not stat.S_ISDIR(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o077:
        raise ValueError('Private sensor state is missing or has unsafe ownership/mode')
    manifest_path = source / 'manifest.json'
    info = manifest_path.lstat()
    if not stat.S_ISREG(info.st_mode) or info.st_uid != 0 or info.st_mode & 0o077:
        raise ValueError('Sensor manifest must be a private root-owned regular file')
    manifest = json.loads(manifest_path.read_text())
    if manifest['format'] != 1 or manifest['owner'] != config['hostname']:
        raise ValueError('Sensor calibration was provisioned for a different phone')
    files = manifest['files']
    if not 4 <= len(files) <= 8192:
        raise ValueError('Invalid sensor input count')
    required = {'sensors/sns_reg.conf', 'sensors/sns_reg_version', 'sensors/cali_coe'}
    if not required <= files.keys():
        raise ValueError('Required sensor configuration is missing')
    for name in files:
        path = PurePosixPath(name)
        if path.is_absolute() or '..' in path.parts or str(path) != name or path.parts[0] != 'sensors':
            raise ValueError('Invalid sensor input path')
        if name not in required and (len(path.parts) != 3 or path.parts[:2] != ('sensors', 'registry')):
            raise ValueError('Unexpected sensor input path')
    if regular_files(source / 'root', private=True) != files:
        raise ValueError('Private sensor files differ from their provisioning manifest')
    root = RUNTIME / 'root'
    if root.exists():
        raise RuntimeError('Previous sensor runtime root remains; stop the setup service first')
    shutil.copytree(source / 'root', root)
    if regular_files(root, private=True) != files:
        raise ValueError('Sensor runtime copy failed integrity verification')
    # Match the stock registry's socinfo lookups without exposing host sysfs.
    actual = {'soc_id': read('/sys/devices/soc0/soc_id'),
              'hardware_platform': read('/sys/kernel/debug/qcom_socinfo/hardware_platform'),
              'platform_subtype': read('/sys/kernel/debug/qcom_socinfo/hardware_platform_subtype'),
              'platform_version': read('/sys/kernel/debug/qcom_socinfo/platform_version')}
    if actual != {'soc_id': '356', 'hardware_platform': '8', 'platform_subtype': '0', 'platform_version': '65536'}:
        raise ValueError('Unexpected OnePlus 8 platform metadata')
    (root / 'socinfo').mkdir(mode=0o700)
    for name, value in {'hw_platform': 'MTP', 'platform_subtype': 'Unknown',
                        'platform_subtype_id': '0', 'platform_version': '65536',
                        'soc_id': '356', 'revision': '2.1'}.items():
        (root / 'socinfo' / name).write_text(value + '\n')


def verify_firmware(config):
    package = Path(config['firmware'])
    root = package / 'lib/firmware/oneplus8-stock-sensors'
    manifest = json.loads((package / 'share/oneplus8-sensors/firmware.json').read_text())
    if (manifest['smem_item'], manifest['smem_size'], manifest['hardware_choices']) != (130, 4768, 2):
        raise ValueError('Firmware and sensor configuration ABI do not match')
    expected = manifest['files']
    if set(expected) != {'slpi.mdt', *(f'slpi.b{i:02}' for i in range(22))}:
        raise ValueError('Unexpected sensor firmware allowlist')
    if {p.name for p in root.iterdir()} != set(expected):
        raise ValueError('Unexpected sensor firmware files')
    for name, identity in expected.items():
        p = root / name
        if not p.is_file() or p.is_symlink():
            raise ValueError('Firmware must consist of regular files')
        data = p.read_bytes()
        if len(data) != identity['size'] or hashlib.sha256(data).hexdigest() != identity['sha256']:
            raise ValueError('Sensor firmware integrity check failed')
    # This package is linked only at /lib/firmware, the last standard search
    # directory. Reject every earlier path, including compressed alternatives.
    release = os.uname().release
    search = read('/sys/module/firmware_class/parameters/path')
    earlier = ([Path(search)] if search else []) + [
        Path('/lib/firmware/updates') / release, Path('/lib/firmware/updates'),
        Path('/lib/firmware') / release]
    for base in earlier:
        for name in expected:
            for suffix in ('', '.xz', '.zst'):
                shadow = base / 'oneplus8-stock-sensors' / (name + suffix)
                if shadow.exists() or shadow.is_symlink():
                    raise ValueError('An earlier firmware search path shadows the selected package')
    return root


def wait_fastrpc():
    run('udevadm', 'settle', '--timeout=5')
    deadline = time.monotonic() + 5
    previous = None
    since = 0
    while time.monotonic() < deadline:
        try:
            info = Path('/dev/fastrpc-sdsp').stat()
            identity = info.st_ino, info.st_rdev
            sysdev = Path(f'/sys/dev/char/{os.major(info.st_rdev)}:{os.minor(info.st_rdev)}')
            if not stat.S_ISCHR(info.st_mode) or not sysdev.exists():
                identity = None
        except FileNotFoundError:
            identity = None
        if identity is not None and identity == previous:
            if time.monotonic() - since >= 0.5:
                return
        else:
            previous, since = identity, time.monotonic()
        time.sleep(0.1)
    raise RuntimeError('SLPI FastRPC device did not stabilize')


def prepare_start(firmware):
    if (STATE.exists() or SELECTOR.exists()
            or (RUNTIME / 'root').exists() or (RUNTIME / 'root').is_symlink()):
        raise RuntimeError('Previous sensor setup remains; stop the setup service first')
    # /lib/firmware is persistent, whereas ownership state and the loaded
    # module disappear on reboot. An unclean shutdown can leave this exact
    # immutable firmware link behind. Never remove current-boot state or a
    # link/file belonging to another firmware installation.
    if LINK.is_symlink() and os.readlink(LINK) == str(firmware):
        LINK.unlink()
    elif LINK.exists() or LINK.is_symlink():
        raise RuntimeError('Sensor firmware path belongs to another installation')


def start(config):
    check_device(config)
    firmware = verify_firmware(config)
    prepare_start(firmware)
    processor = remoteproc()
    original = read(processor / 'firmware')
    initial_state = read(processor / 'state')
    if original != ORIGINAL or initial_state not in ('running', 'offline'):
        raise RuntimeError('SLPI is not in its normal firmware state')
    # Record ownership before the first change; ExecStopPost also handles failed starts.
    save_state({'format': 1, 'boot': read('/proc/sys/kernel/random/boot_id'),
                'original': original, 'initial_state': initial_state,
                'firmware_directory': str(firmware), 'hostname': config['hostname']})
    copy_private_state(config)
    LINK.symlink_to(firmware)
    run('insmod', config['module'])
    if read(SELECTOR) != 'N':
        raise RuntimeError('Sensor module did not start unconfigured')
    if initial_state == 'running':
        (processor / 'state').write_text('stop')
    if read(processor / 'state') != 'offline':
        raise RuntimeError('Cannot configure sensors while SLPI is running')
    (processor / 'firmware').write_text(FIRMWARE)
    SELECTOR.write_text('1')
    if read(SELECTOR) != 'Y':
        raise RuntimeError('Sensor configuration was not applied')
    (processor / 'state').write_text('start')
    if read(processor / 'state') != 'running':
        raise RuntimeError('Stock SLPI did not start')
    wait_fastrpc()
    print('Stock SLPI configured; private sensor registry is ready for FastRPC', flush=True)


def consumers_stopped():
    for unit in ('oneplus8-sensors-rpc.service', 'iio-sensor-proxy.service'):
        fields = dict(line.split('=', 1) for line in run('systemctl', 'show', unit,
                      '-p', 'LoadState,ActiveState,MainPID,ControlPID').splitlines())
        if fields.get('LoadState') == 'not-found':
            continue
        if fields.get('ActiveState') not in ('inactive', 'failed') or fields.get('MainPID') != '0' or fields.get('ControlPID') != '0':
            raise RuntimeError(f'Stop {unit} before restoring SLPI')


def stop(config):
    if not STATE.exists():
        return
    saved = json.loads(STATE.read_text())
    if (saved['format'] != 1 or saved['boot'] != read('/proc/sys/kernel/random/boot_id')
            or saved['hostname'] != socket.gethostname() or saved['original'] != ORIGINAL
            or saved['initial_state'] not in ('running', 'offline')):
        raise ValueError('Cannot attribute the saved sensor setup')
    consumers_stopped()
    processor = remoteproc()
    if read(processor / 'firmware') not in (ORIGINAL, FIRMWARE):
        raise RuntimeError('SLPI firmware changed outside this service')
    if SELECTOR.exists():
        if read(processor / 'state') == 'running':
            (processor / 'state').write_text('stop')
        if read(processor / 'state') != 'offline':
            raise RuntimeError('Cannot restore SMEM while SLPI is running')
        if read(SELECTOR) == 'Y':
            SELECTOR.write_text('0')
        if read(SELECTOR) != 'N':
            raise RuntimeError('SMEM was not restored')
        run('rmmod', MODULE)
    if read(processor / 'state') == 'running' and (read(processor / 'firmware') != ORIGINAL or saved['initial_state'] == 'offline'):
        (processor / 'state').write_text('stop')
    if read(processor / 'state') == 'offline':
        (processor / 'firmware').write_text(ORIGINAL)
        if saved['initial_state'] == 'running':
            (processor / 'state').write_text('start')
    if read(processor / 'firmware') != ORIGINAL or read(processor / 'state') != saved['initial_state']:
        raise RuntimeError('Original SLPI state was not restored')
    if LINK.is_symlink():
        if os.readlink(LINK) != saved['firmware_directory']:
            raise RuntimeError('Firmware link has a different owner')
        LINK.unlink()
    elif LINK.exists():
        raise RuntimeError('Firmware path changed outside this service')
    root = RUNTIME / 'root'
    if root.exists():
        shutil.rmtree(root)
    STATE.unlink()
    print('Original SLPI firmware and sensor configuration restored', flush=True)


def ready(config):
    deadline = time.monotonic() + 30
    while time.monotonic() < deadline:
        try:
            output = run(config['libssc'] + '/bin/ssccli', '--sensor', 'light', '--timeout', '1', timeout=5)
            if 'Light sensor measurement:' in output:
                print('SSC light discovery and measurements are ready', flush=True)
                return
        except (subprocess.CalledProcessError, subprocess.TimeoutExpired):
            pass
        time.sleep(1)
    raise RuntimeError('Sensor registry did not become ready')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('action', choices=('start', 'stop', 'ready'))
    parser.add_argument('configuration', type=Path)
    args = parser.parse_args()
    config = json.loads(args.configuration.read_text())
    os.umask(0o077)
    # This directory is created by tmpfiles and survives runtime-root cleanup.
    with Path('/run/oneplus8-sensors-control/lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        {'start': start, 'stop': stop, 'ready': ready}[args.action](config)


if __name__ == '__main__':
    main()

"""Prepare the exact-kernel relay and a separate cameraserver-owned device node."""
import argparse
import grp
import os
import pwd
from pathlib import Path
import stat
import subprocess

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--module', type=Path, required=True)
parser.add_argument('--build-id', type=Path, required=True)
parser.add_argument('--user', required=True)
parser.add_argument('--insmod', required=True)
parser.add_argument('--udevadm', required=True)
parser.add_argument('--v4l', required=True)
parser.add_argument('--planar-rear', action='store_true')
parser.add_argument('--planar-front', action='store_true')
args = parser.parse_args()
control = Path('/run/waydroid-camera-control')
if control.is_symlink():
    raise RuntimeError('Preserve unmanaged camera control directory')
control.mkdir(mode=0o2750, exist_ok=True)
os.chown(control, pwd.getpwnam(args.user).pw_uid, 1006)
os.chmod(control, 0o2750)
expected = (args.module / 'share/oneplus8-v4l2loopback/baseline-kernel').read_text().strip()
if os.path.realpath('/run/booted-system/kernel') != expected + '/Image.gz':
    raise RuntimeError('Camera relay module does not match the running kernel')

def run(*command):
    return subprocess.run(command, check=True, capture_output=True, text=True, timeout=15).stdout

release = os.uname().release
module_file = args.module / 'lib/modules' / release / 'extra/v4l2loopback.ko'
expected_version = run(str(Path(args.insmod).with_name('modinfo')), '-F', 'srcversion', str(module_file)).strip()
if not expected_version:
    raise RuntimeError('Camera relay has no verifiable source identity')
loaded = Path('/sys/module/v4l2loopback')
if loaded.exists():
    # Several private mode tables share a kernel srcversion while producing different binaries.
    build_id = args.build_id.read_bytes()
    if ((loaded / 'srcversion').read_text().strip() != expected_version or not build_id or
            (loaded / 'notes/.note.gnu.build-id').read_bytes() != build_id):
        raise RuntimeError('Preserve unrelated preloaded loopback module')
else:
    run(args.insmod, str(module_file),
        'devices=2', 'video_nr=42,43', 'exclusive_caps=0,0',
        'card_label=AndroidRearCamera,AndroidFrontCamera', 'max_buffers=4')
run(args.udevadm, 'settle', '--timeout=5')
devices = [(Path('/dev/video42'), 'AndroidRearCamera'),
           (Path('/dev/video43'), 'AndroidFrontCamera')]
for device, label in devices:
    if not Path('/sys/devices/virtual/video4linux', device.name).exists() or not stat.S_ISCHR(device.stat().st_mode):
        raise RuntimeError('Camera relay device is not the prepared virtual camera')
    if Path('/sys/class/video4linux', device.name, 'name').read_text().strip() != label:
        raise RuntimeError('Preserve unrelated virtual camera at ' + device.name)
# v4l2-ctl applies controls before formats, irrespective of argument order.
# Unlock first, configure, then lock in a separate invocation; combining them
# locks a fresh device to its default BGR4 format before MJPEG can be selected.
# /run is nodev; a device alias bound from there cannot be opened in Android.
directory = Path('/dev/waydroid-camera')
directory.mkdir(mode=0o755, exist_ok=True)
for device, _ in devices:
    run(args.v4l, '-d', str(device), '--set-ctrl=keep_format=0')
    planar = args.planar_rear if device.name == 'video42' else args.planar_front
    fourcc = 'NV12' if planar else 'MJPG'
    run(args.v4l, '-d', str(device), f'--set-fmt-video-out=width=1280,height=960,pixelformat={fourcc}')
    if fourcc == 'NV12':
        run(args.v4l, '-d', str(device), '--set-ctrl=sustain_framerate=0')
    run(args.v4l, '-d', str(device), '--set-output-parm=15')
    run(args.v4l, '-d', str(device), '--set-ctrl=keep_format=1')
    os.chown(device, 0, grp.getgrnam('video').gr_gid)
    os.chmod(device, 0o660)
    alias = directory / device.name
    rdev = device.stat().st_rdev
    if alias.exists() or alias.is_symlink():
        info = alias.lstat()
        if not stat.S_ISCHR(info.st_mode) or info.st_rdev != rdev:
            raise RuntimeError('Preserve unmanaged Android camera node')
    else:
        os.mknod(alias, stat.S_IFCHR | 0o660, rdev)
    os.chown(alias, 1047, 1006)  # Android cameraserver:camera; host node stays root:video.
    os.chmod(alias, 0o660)
print('Private Android rear and front camera relays prepared')

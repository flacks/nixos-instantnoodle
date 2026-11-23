#!/usr/bin/env python3
"""Extract the AArch64 GNSS link libraries from pinned Waydroid images."""
import pathlib
import struct
import subprocess
import sys

system, vendor, out = map(pathlib.Path, sys.argv[1:])
names = [
    ('libbinder_ndk.so', [(system, '/system/lib64')]),
    ('liblog.so', [(system, '/system/lib64')]),
    ('libbase.so', [(system, '/system/lib64')]),
    ('libc++.so', [(system, '/system/lib64')]),
    ('libc.so', [(system, '/system/apex/com.android.runtime/lib64/bionic')]),
    ('libm.so', [(system, '/system/apex/com.android.runtime/lib64/bionic')]),
    ('libdl.so', [(system, '/system/apex/com.android.runtime/lib64/bionic')]),
    ('libstdc++.so', [(system, '/system/lib64')]),
    ('android.hardware.gnss-V2-ndk.so',
     [(system, '/system/apex/com.android.vndk.current/lib64')]),
]
out.mkdir(parents=True, exist_ok=True)
for name, roots in names:
    for image, root in roots:
        destination = out / name
        destination.unlink(missing_ok=True)
        subprocess.run(['debugfs', '-R', f'dump {root}/{name} {destination}', str(image)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, check=True)
        if destination.is_file():
            header = destination.read_bytes()[:20]
            if header[:5] == b'\x7fELF\x02' and header[5] == 1 and \
                    struct.unpack_from('<H', header, 18)[0] == 183:
                break
    else:
        raise SystemExit('Missing AArch64 Android library: ' + name)
print(f'Extracted {len(names)} Android GNSS link libraries')

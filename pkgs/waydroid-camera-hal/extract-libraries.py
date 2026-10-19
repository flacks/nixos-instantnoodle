"""Extract ARM32 link libraries from the qualified public Android image pair."""
from pathlib import Path
import struct
import subprocess
import sys

def arm32(header):
    return (len(header)>=52 and header[:7]==b'\x7fELF\x01\x01\x01'
            and struct.unpack_from('<H',header,18)[0]==40)

def extract(system,vendor,out):
    names=['libc++.so','liblog.so','libutils.so','libcutils.so','libhidlbase.so',
           'libhardware.so','libcamera_metadata.so','libsync.so','libyuv.so',
           'libjpeg.so','libexif.so','libtinyxml2.so','libgralloctypes.so','libfmq.so',
           'camera.device@3.2-impl.so','camera.device@3.3-impl.so']
    versions={'camera.device':['3.2','3.3','3.4'],'camera.common':['1.0'],
              'camera.provider':['2.4'],'graphics.mapper':['2.0','3.0','4.0'],
              'graphics.common':['1.0','1.1','1.2']}
    names += ['android.hardware.'+name+'@'+version+'.so' for name,items in versions.items() for version in items]
    out.mkdir(parents=True,exist_ok=True)
    for name in names:
        destination=out/name
        for image,root in [(vendor,'/lib'),(system,'/system/lib'),
                           (system,'/system/apex/com.android.vndk.current/lib')]:
            destination.unlink(missing_ok=True)
            subprocess.run(['debugfs','-R',f'dump {root}/{name} {destination}',str(image)],
                           stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True)
            if destination.is_file() and arm32(destination.read_bytes()[:52]):break
        else:raise RuntimeError('Missing ARM32 Android link library: '+name)
    print(f'Extracted {len(names)} ARM Android link libraries')

if __name__=='__main__':extract(*map(Path,sys.argv[1:]))

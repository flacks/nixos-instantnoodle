#!/usr/bin/env python3
"""Extract only generic AArch64 link libraries from pinned Waydroid OTA images."""
import pathlib,struct,subprocess,sys,tempfile
system,vendor,out=map(pathlib.Path,sys.argv[1:])
names=['libc++.so','liblog.so','libutils.so','libcutils.so','libhardware.so','libhidlbase.so','libsync.so','libui.so','libdrm.so','libEGL.so','libGLESv2.so']+[f'vendor.waydroid.{p}@{v}.so' for p,vs in [('clipboard',['1.0']),('display',['1.0','1.1','1.2']),('task',['1.0']),('window',['1.0','1.1','1.2'])] for v in vs]
out.mkdir(parents=True,exist_ok=True)
for name in names:
 for image,root in [(vendor,'/lib64'),(system,'/system/lib64'),(system,'/system/apex/com.android.vndk.v33/lib64')]:
  dest=out/name
  dest.unlink(missing_ok=True)
  subprocess.run(['debugfs','-R',f'dump {root}/{name} {dest}',str(image)],stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True)
  if dest.is_file():
   h=dest.read_bytes()[:20]
   if h[:5]==b'\x7fELF\x02' and h[5]==1 and struct.unpack_from('<H',h,18)[0]==183:break
 else:raise SystemExit('Missing AArch64 library: '+name)
print(f'Extracted {len(names)} Android link libraries')

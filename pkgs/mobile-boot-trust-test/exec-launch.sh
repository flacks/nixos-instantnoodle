# Runs as PID 1 inside fresh mount and PID namespaces. No host directory is
# exposed to the eventual generation except its verified read-only root.
set -eu
test "$$" = 1
test "$#" = 6
target=$1 runtime=$2 applet=$3 init=$4 expected=$5 variant=$6
oldroot=/run/mobile-stage1-trust-fixture/exec-root
mkdir -p "$oldroot"
mount -t tmpfs -o mode=0700,size=64M tmpfs "$oldroot"
mkdir -p "$oldroot/nix/store" "$oldroot/mnt" "$oldroot/proc" "$oldroot/sys" "$oldroot/dev" "$oldroot/run"
cp -a "$runtime" "$oldroot/nix/store/"
cp "$applet" "$oldroot/child.mrb"
ln -s /child.mrb "$oldroot/init"
printf 'disposable\n' > "$oldroot/old-root-only"
# This interpreter exists ONLY in the old root. The negative case must fail.
ln -s "$runtime/bin/sh" "$oldroot/old-root-interpreter"
mount --bind "$target" "$oldroot/mnt"
mount -o remount,bind,ro,nodev,nosuid,exec "$oldroot/mnt"
if test "$variant" = shadow; then
  mount --bind "$oldroot/old-root-only" "$oldroot/mnt$init"
fi
if test "$variant" = shadow-library; then
  count=0
  for library in "$oldroot"/mnt/nix/store/*-glibc-*/lib/libc.so.6; do
    test -f "$library"
    mount --bind "$oldroot/old-root-only" "$library"
    count=$((count + 1))
  done
  test "$count" = 1
fi
if test "$variant" = wrong-device; then expected=1; fi
mount -t proc -o nosuid,nodev,noexec proc "$oldroot/proc"
for part in sys dev run; do
  mount -t tmpfs -o nosuid,nodev,noexec,mode=0755,size=1M tmpfs "$oldroot/$part"
done
exec chroot "$oldroot" "$runtime/bin/env" -i PATH="$runtime/bin" \
  MOBILE_FIXTURE_ROOT_DEVICE="$expected" \
  LD_LIBRARY_PATH="$runtime/lib" ENV=/old-root-only BASH_ENV=/old-root-only \
  "$runtime/bin/loader" /child.mrb "$init"

#!/usr/bin/env bash
set -euo pipefail
[ "$(uname -m)" = aarch64 ]
ROOT="$PWD"
TOOLS="${NATIVE_TOOLS:?}"
export PATH="$TOOLS/bin:$PATH"
cd "$ROOT"
mkdir -p bin prefix build
for kind in cc cxx; do
 compiler=clang; [ "$kind" = cc ] || compiler=clang++
 cat > "bin/$kind" <<EOF
#!@bash@
exec "$TOOLS/bin/$compiler" -Qunused-arguments --target=aarch64-linux-android30 --sysroot="$ROOT/sysroot" -resource-dir="$ROOT/clang-resource" -fuse-ld="$TOOLS/bin/ld.lld" "\$@"
EOF
 chmod +x "bin/$kind"
done
export CC="$ROOT/bin/cc" CXX="$ROOT/bin/cxx" AR=ar RANLIB=ranlib STRIP=strip
export PKG_CONFIG_PATH_FOR_BUILD="${SCANNER_PC:?}"
export CFLAGS="-O2 -fPIC -ffile-prefix-map=$ROOT=/usr/src/waydroid -ffile-prefix-map=/nix/store=/usr/src/nix"
if [ ! -e prefix/lib/libffi.a ]; then
 mkdir -p build/ffi
 (cd build/ffi && ../../dependency-sources/libffi/libffi-3.4.6/configure --host=aarch64-linux-android --prefix="$ROOT/prefix" --disable-shared --enable-static --disable-docs && make -j8 && make install)
fi
cat > build/android.ini <<EOF
[binaries]
c = '$ROOT/bin/cc'
cpp = '$ROOT/bin/cxx'
ar = '$TOOLS/bin/ar'
strip = '$TOOLS/bin/strip'
pkg-config = '$TOOLS/bin/pkg-config'
[built-in options]
c_args = ['-O2', '-fPIC', '-ffile-prefix-map=$ROOT=/usr/src/waydroid', '-ffile-prefix-map=/nix/store=/usr/src/nix']
pkg_config_path = '$ROOT/prefix/lib/pkgconfig'
[properties]
needs_exe_wrapper = true
[host_machine]
system = 'android'
cpu_family = 'aarch64'
cpu = 'aarch64'
endian = 'little'
EOF
if [ ! -e prefix/lib/libwayland-client.a ]; then
 meson setup build/wayland dependency-sources/wayland/wayland-1.25.0 --cross-file build/android.ini --prefix="$ROOT/prefix" --libdir=lib -Ddefault_library=static -Ddocumentation=false -Dtests=false -Ddtd_validation=false -Dscanner=false
 ninja -C build/wayland install
fi
if [ ! -e prefix/lib/libxkbcommon.a ]; then
 meson setup build/xkb dependency-sources/xkbcommon/libxkbcommon-1.7.0 --cross-file build/android.ini --prefix="$ROOT/prefix" --libdir=lib -Ddefault_library=static -Denable-x11=false -Denable-wayland=false -Denable-docs=false -Denable-tools=false -Denable-xkbregistry=false
 ninja -C build/xkb libxkbcommon.a
 install -m644 build/xkb/libxkbcommon.a prefix/lib/libxkbcommon.a
 cp -r dependency-sources/xkbcommon/libxkbcommon-1.7.0/include/xkbcommon prefix/include/
fi
# Android interface sources and HIDL headers are pinned in the input manifest.
SRC="$ROOT/source/hwcomposer"
WNV="$ROOT/prereqs"
GEN="$ROOT/reference/gen"
INC=(-I"$SRC" -I"$GEN" -I"$WNV/hidl-out" -I"$ROOT/prefix/include")
for p in aosp_libhidl/transport/include aosp_libhidl/base/include aosp_libhwbinder/include aosp_fmq/include aosp_fmq/base aosp_system_core/libcutils/include aosp_system_core/libutils/include aosp_system_core/libsync/include aosp_system_core aosp_system_core/libsystem/include aosp_system_core/libprocessgroup/include android_system_logging/liblog/include aosp_libbase/include aosp_frameworks_native/libs/ui/include aosp_frameworks_native/libs/nativewindow/include aosp_frameworks_native/libs/nativebase/include aosp_frameworks_native/libs/arect/include aosp_frameworks_native/libs/math/include aosp_frameworks_native/libs/gui/include aosp_libhardware/include minigbm; do INC+=(-I"$WNV/$p"); done
DRM="$ROOT/dependency-sources/libdrm/libdrm-2.4.133"
INC+=(-I"$DRM" -I"$DRM/include/drm" -I"$DRM/android")
mkdir -p build/hwc
OBJS=()
for s in "$ROOT/reference/libcxx_compat.cpp" "$SRC/extension.cpp" "$SRC/gralloc_handler.cpp" "$SRC/hwcomposer.cpp" "$SRC/wayland-hwc.cpp" "$SRC/WaydroidClipboard.cpp" "$SRC/WaydroidWindow.cpp" "$SRC/egl-tools.cpp" "$SRC/modes/waydroid_mode.cpp" "$SRC/modes/closed.cpp" "$SRC/modes/full-ui.cpp" "$SRC/modes/multi-window.cpp" "$SRC/modes/single-window.cpp"; do
 o="build/hwc/$(basename "${s%.cpp}").o"
 echo "CXX $(basename "$s")"
 "$CXX" -ffile-prefix-map="$ROOT"=/usr/src/waydroid -ffile-prefix-map=/nix/store=/usr/src/nix -O2 -fPIC -DNDEBUG -UDEBUG -std=c++17 -isystem "$ROOT/reference/libcxx-override" -Wall -Wno-unused-parameter -Wno-deprecated-declarations -fno-exceptions -fno-rtti '-DLOG_TAG="hwcomposer"' -D__ANDROID_VNDK__ -D__ANDROID_USE_LIBLOG_SAFETY_NET=0 "${INC[@]}" -c "$s" -o "$o"
 OBJS+=("$o")
done
for s in "$GEN"/*-protocol.c; do
 o="build/hwc/$(basename "${s%.c}").o"
 "$CC" -ffile-prefix-map="$ROOT"=/usr/src/waydroid -ffile-prefix-map=/nix/store=/usr/src/nix -O2 -fPIC "${INC[@]}" -c "$s" -o "$o"
 OBJS+=("$o")
done
LIBS=(-lc++ -llog -lutils -lcutils -lhardware -lhidlbase -lsync -lui -ldrm -lEGL -lGLESv2)
for n in "$ROOT/link-libraries"/vendor.waydroid.*.so; do LIBS+=(-l:"$(basename "$n")"); done
"$CXX" -shared -o build/hwc/hwcomposer.waydroid.so "${OBJS[@]}" -nostdlib++ "$ROOT/prefix/lib/libwayland-client.a" "$ROOT/prefix/lib/libffi.a" "$ROOT/prefix/lib/libxkbcommon.a" -L"$ROOT/link-libraries" "${LIBS[@]}" -Wl,--no-undefined -Wl,-soname,hwcomposer.waydroid.so
readelf -h build/hwc/hwcomposer.waydroid.so
sha256sum build/hwc/hwcomposer.waydroid.so

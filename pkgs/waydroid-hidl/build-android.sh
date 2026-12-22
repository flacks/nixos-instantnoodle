#!/usr/bin/env bash
set -euo pipefail
mkdir generated objects
for package in android.hidl.base@1.0 android.hidl.manager@1.{0,1,2}; do
  for kind in c++-headers c++-sources; do
    hidl-gen -o generated -L "$kind" -r "android.hidl:$PWD/libhidl/transport" "$package"
  done
done

target=(--target=aarch64-linux-android33 --sysroot="$PWD/ndk/sysroot" -resource-dir="$PWD/ndk/clang-resource")
includes=(-Igenerated -Ilibhidl/base/include -Ilibhidl/transport/include -Ilibhwbinder/include)
for dir in backtrace aosp_system_core/{libutils,libsystem,libcutils,libprocessgroup,libvndksupport}/include \
           aosp_system_core android_system_logging/liblog/include aosp_libbase/include \
           aosp_fmtlib/include aosp_fmq/base aosp_fmq/include tinyxml2; do
  includes+=("-Iprereqs/$dir")
done

# Build the same four sets of sources as the Android 13 combined libhidlbase.
mapfile -t generated < <(find generated -name '*.cpp' | sort)
test "${#generated[@]}" -gt 0
files=(libhidl/base/*.cpp libhidl/transport/*.cpp libhwbinder/*.cpp prereqs/tinyxml2/tinyxml2.cpp "${generated[@]}")
flags=(-std=c++17 -O2 -DNDEBUG -fvisibility-inlines-hidden -fno-sized-deallocation -femulated-tls -fPIC -fno-exceptions -fno-rtti -nostdinc++ -isystem prereqs/aosp_libcxx/include
       -D_LIBCPP_SUPPORT_XLOCALE_POSIX_L_FALLBACK_H -D__ANDROID_USE_LIBLOG_SAFETY_NET=0
       -D__ANDROID_DEBUGGABLE__ -DLIBHIDL_TARGET_DEBUGGABLE -DENFORCE_VINTF_MANIFEST
       -ffunction-sections -fdata-sections -fstack-protector-strong -D_FORTIFY_SOURCE=2 "-fsanitize=signed-integer-overflow,unsigned-integer-overflow"
       "-fsanitize-trap=signed-integer-overflow,unsigned-integer-overflow"
       "-ffile-prefix-map=$PWD=/usr/src/android-hidl" -ffile-prefix-map=/nix/store=/usr/src/nix)
pids=()
wait_batch() {
  local pid
  for pid in "${pids[@]}"; do
    wait "$pid"
  done
  pids=()
}

for src in "${files[@]}"; do
  echo "CXX $src"
  clang++ "${target[@]}" "${flags[@]}" "${includes[@]}" -c "$src" -o "objects/${src//\//_}.o" &
  pids+=("$!")
  if (( ${#pids[@]} >= NIX_BUILD_CORES )); then
    wait_batch
  fi
done
wait_batch

clang++ "${target[@]}" -fuse-ld=lld -shared -nostdlib++ -o libhidlbase.so objects/*.o \
  -Wl,--gc-sections,--no-undefined,-z,relro,-z,now,-soname,libhidlbase.so,--build-id=sha1 \
  -Llibs -lbase -llog -lutils -lcutils -lvndksupport -lc++ -lm -ldl
llvm-strip --strip-unneeded libhidlbase.so
clang "${target[@]}" -fuse-ld=lld -O2 -Wall -Wextra -Werror -fPIE -pie \
  -Wl,--dynamic-linker=/system/bin/linker64,-z,relro,-z,now -o decoder decoder.c -lmediandk
llvm-strip --strip-unneeded decoder

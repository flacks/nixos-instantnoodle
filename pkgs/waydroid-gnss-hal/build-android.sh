#!/usr/bin/env bash
set -euo pipefail
[ "$(uname -m)" = aarch64 ]
ROOT="$PWD"
GEN="$ROOT/generated"
INC=(-I"$GEN/include" -isystem "$ROOT/libcxx-override"
     -I"$ROOT/source/frameworks/native/libs/binder/ndk/include_cpp"
     -I"$ROOT/source/frameworks/native/libs/binder/ndk/include_ndk"
     -I"$ROOT/source/frameworks/native/libs/binder/ndk/include_platform"
     -I"$ROOT/source/frameworks/native/libs/nativebase/include"
     -I"$ROOT/source/frameworks/native/libs/nativewindow/include"
     -I"$ROOT/source/frameworks/native/libs/arect/include")
CXX=(clang++ --target=aarch64-linux-android33 --sysroot="$ROOT/sysroot"
     -resource-dir="$ROOT/clang-resource")
FLAGS=(-std=c++17 -O2 -fPIE -ffunction-sections -fdata-sections -Wall -Wextra
       -Werror -Wno-deprecated-declarations -fno-exceptions -fno-rtti
       -ffile-prefix-map="$ROOT"=.
       -ffile-prefix-map=/nix/store=/nix)
mkdir -p build
OBJECTS=()
"${CXX[@]}" "${FLAGS[@]}" "${INC[@]}" -c "$ROOT/libcxx-compat.cpp" -o build/libcxx-compat.o
OBJECTS+=(build/libcxx-compat.o)
for source in $(find "$GEN/src" -name '*.cpp' | sort); do
    object="build/$(basename "${source%.cpp}").o"
    "${CXX[@]}" "${FLAGS[@]}" "${INC[@]}" -c "$source" -o "$object"
    OBJECTS+=("$object")
done
"${CXX[@]}" "${FLAGS[@]}" "${INC[@]}" -c "$ROOT/gnss-waydroid.cpp" -o build/gnss-waydroid.o
OBJECTS+=(build/gnss-waydroid.o)
"${CXX[@]}" -pie -nostdlib++ -Wl,-z,lazy -Wl,--gc-sections -Wl,--as-needed \
    -o build/android.hardware.gnss-service.waydroid "${OBJECTS[@]}" \
    -fuse-ld=lld -L"$ROOT/link-libraries" -l:android.hardware.gnss-V2-ndk.so \
    -lc++ -lbinder_ndk -llog -lbase
llvm-strip build/android.hardware.gnss-service.waydroid

#!/usr/bin/env bash
set -euo pipefail
test "$(uname -m)" = aarch64
ROOT="$PWD"
COMMON="$ROOT/source/camera/common/1.0/default"
DEVICE="$ROOT/source/camera/device/3.4/default"
INC=(-I"$ROOT/generated" -I"$DEVICE/include/ext_device_v3_4_impl" -I"$COMMON/include" -I"$ROOT/source/camera/device/3.2/default")
for path in aosp_libhidl/transport/include aosp_libhidl/base/include aosp_libhwbinder/include aosp_fmq/include aosp_fmq/base \
    aosp_system_core/libcutils/include aosp_system_core/libutils/include aosp_system_core/libsync/include \
    aosp_system_core/libsystem/include aosp_system_core/libprocessgroup/include android_system_logging/liblog/include \
    aosp_libbase/include aosp_libhardware/include aosp_frameworks_native/libs/ui/include aosp_frameworks_native/libs/nativewindow/include \
    aosp_frameworks_native/libs/nativebase/include aosp_frameworks_native/libs/arect/include aosp_frameworks_native/libs/gralloc/types/include \
    media/camera/include media/private/camera/include libyuv/files/include jpeg tinyxml2 libexif; do INC+=(-I"$ROOT/prereqs/$path"); done
CXX=(clang++ --target=armv7a-linux-androideabi30 --sysroot="$ROOT/sysroot" -resource-dir="$ROOT/clang-resource" -fuse-ld=lld)
FLAGS=(-std=c++17 -nostdinc++ -O2 -fPIC -fno-exceptions -fno-rtti -D__ANDROID_VNDK__ -D__ANDROID_USE_LIBLOG_SAFETY_NET=0
       -D_LIBCPP_SUPPORT_XLOCALE_POSIX_L_FALLBACK_H
       -ffile-prefix-map="$ROOT"=/usr/src/android-camera -ffile-prefix-map=/nix/store=/usr/src/nix
       -isystem "$ROOT/prereqs/aosp_libcxx/include")
OBJECTS=()
# Reuse the existing versioned camera-common ABI exported by 3.2-impl, rather
# than duplicating its mapper/metadata helpers or shipping Android support libs.
for path in "$DEVICE/ExternalCameraDevice.cpp" "$DEVICE/ExternalCameraDeviceSession.cpp" "$DEVICE/ExternalCameraUtils.cpp" "$COMMON/Exif.cpp"; do
    object="build/$(basename "${path%.cpp}").o"
    echo "CXX $(basename "$path")"
    "${CXX[@]}" "${FLAGS[@]}" "${INC[@]}" -c "$path" -o "$object"
    OBJECTS+=("$object")
done
LIBS=()
for path in link-libraries/*.so; do LIBS+=(-l:"$(basename "$path")"); done
"${CXX[@]}" -shared -nostdlib++ -o build/camera.device@3.4-external-impl.so "${OBJECTS[@]}" \
    -L"$ROOT/link-libraries" "${LIBS[@]}" -Wl,--no-undefined -Wl,-soname,camera.device@3.4-external-impl.so
llvm-strip --strip-unneeded build/camera.device@3.4-external-impl.so

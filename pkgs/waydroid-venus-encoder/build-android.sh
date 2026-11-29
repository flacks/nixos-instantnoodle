set -euo pipefail
incs=()
for dir in aosp_frameworks_native/headers/media_plugin aosp_frameworks_native/headers/media_plugin/media/openmax \
    aosp_frameworks_native/libs/nativebase/include aosp_frameworks_native/libs/nativewindow/include \
    aosp_frameworks_native/libs/ui/include aosp_frameworks_native/libs/arect/include \
    aosp_libhardware/include aosp_system_core/libcutils/include aosp_system_core/libutils/include \
    aosp_system_core/libsystem/include aosp_libbase/include android_system_logging/liblog/include \
    frameworks_av/media/libstagefright/omx/include frameworks_av/media/libstagefright/foundation/include \
    frameworks_av/media/libstagefright/include libyuv/files/include; do
    incs+=(-I"prereqs/$dir")
done
clang++ --target=armv7a-linux-androideabi30 --sysroot="$ANDROID_NDK/sysroot" \
    -resource-dir="$ANDROID_NDK/clang-resource" -fuse-ld=lld -std=gnu++17 -O2 -fPIC \
    -fno-rtti -fno-exceptions -nostdinc++ -isystem prereqs/aosp_libcxx/include \
    -D__ANDROID_VNDK__ -D__ANDROID_USE_LIBLOG_SAFETY_NET=0 -D_LIBCPP_SUPPORT_XLOCALE_POSIX_L_FALLBACK_H \
    -ffile-prefix-map="$PWD"=/usr/src/waydroid-venus -ffile-prefix-map=/nix/store=/usr/src/android \
    "${incs[@]}" -shared -nostdlib++ venus-omx.cpp venus-encoder.cpp \
    -o libstagefrighthw.so -Wl,--no-undefined,--as-needed,-soname,libstagefrighthw.so \
    -L"$OMX_LIBS" -L"$ANDROID_LIBS" -lstagefright_softomx -lstagefright_foundation -lnativewindow -lutils -lcutils -llog -lyuv -lc++
llvm-strip --strip-unneeded libstagefrighthw.so

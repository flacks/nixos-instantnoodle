{
  lib,
  stdenvNoCC,
  fetchurl,
  llvmPackages,
  libgbm,
  unzip,
  e2fsprogs,
  sources,
  androidArm32,
  androidArm64,
  cacheEncoderSurfaces ? false,
}:
let
  archives = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json);
in
stdenvNoCC.mkDerivation {
  pname = "waydroid-camera-gralloc";
  version = "2026-09-27";
  src = "${sources.hardware}/gralloc";
  patches = [ ./blob.patch ] ++ lib.optional cacheEncoderSurfaces ./cached-encoder-surface.patch;
  patchFlags = [
    "-p1"
    "--fuzz=0"
  ];
  outputs = [
    "out"
    "probes"
  ];
  nativeBuildInputs = [
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    llvmPackages.llvm
    unzip
    e2fsprogs
  ];
  dontConfigure = true;
  buildPhase = ''
    tar -xf ${fetchurl archives.libdrm}
    unzip -p ${fetchurl archives.vendor} vendor.img > vendor.img
    build_abi() {
      local abi=$1 target=$2 ndk=$3 libraries=$4 linker=$5
      mkdir -p "$abi/hw"
      debugfs -R "dump /$abi/libgbm_mesa.so $abi/libgbm_mesa.so" vendor.img
      local android=(--target="$target" --sysroot="$ndk/sysroot" -resource-dir="$ndk/clang-resource" -fuse-ld=lld)
      ${lib.optionalString cacheEncoderSurfaces ''
        clang "''${android[@]}" -O2 -fPIC -Ilibdrm-2.4.133/include -c ${./msm-cached.c} -o "$abi/msm-cached.o"
      ''}
      clang++ "''${android[@]}" -std=c++17 -O2 -fPIC -nostdinc++ -nostdlib++ -fno-exceptions -fno-rtti \
        -DNDEBUG -D__ANDROID_VNDK__ -D__ANDROID_USE_LIBLOG_SAFETY_NET=0 -D_LIBCPP_SUPPORT_XLOCALE_POSIX_L_FALLBACK_H \
        -ffile-prefix-map="$PWD"=/usr/src/gralloc -ffile-prefix-map=/nix/store=/usr/src/nix \
        -isystem ${sources.aosp_libcxx}/include -I${sources.aosp_libhardware}/include \
        -I${sources.aosp_system_core}/libcutils/include -I${sources.aosp_system_core}/libsystem/include \
        -I${sources.android_system_logging}/liblog/include -I${lib.getDev libgbm}/include \
        -Ilibdrm-2.4.133 -Ilibdrm-2.4.133/include -shared gralloc.cpp gralloc_gbm.cpp ${lib.optionalString cacheEncoderSurfaces "\"$abi/msm-cached.o\""} \
        -L"$abi" -L"$libraries" -lc++ -lcutils -llog -lgbm_mesa \
        -Wl,--no-undefined,-soname,gralloc.gbm.so -o "$abi/hw/gralloc.gbm.so"
      clang "''${android[@]}" -O2 -Wall -Wextra -Werror -Wl,--dynamic-linker="$linker" ${./blob-probe.c} -landroid -o "$abi/blob-probe"
    }
    build_abi lib armv7a-linux-androideabi30 ${androidArm32.ndk} ${androidArm32.libraries} /system/bin/linker
    build_abi lib64 aarch64-linux-android30 ${androidArm64.ndk} ${androidArm64.libraries} /system/bin/linker64
  '';
  doCheck = true;
  checkPhase = ''
    llvm-readelf -h lib/hw/gralloc.gbm.so | grep -Eq "Machine: +ARM$"
    llvm-readelf -h lib64/hw/gralloc.gbm.so | grep -Eq "Machine: +AArch64$"
    llvm-readelf -l lib/blob-probe | grep -F '[Requesting program interpreter: /system/bin/linker]'
    llvm-readelf -l lib64/blob-probe | grep -F '[Requesting program interpreter: /system/bin/linker64]'
    for abi in lib lib64; do
      llvm-readelf --dyn-syms "$abi/hw/gralloc.gbm.so" | grep -E "OBJECT +GLOBAL +DEFAULT +[0-9]+ HMI$"
    done
  '';
  installPhase = ''
    for abi in lib lib64; do
      mkdir -p "$out/$abi/hw" "$probes/$abi"
      llvm-strip --strip-unneeded "$abi/hw/gralloc.gbm.so" -o "$out/$abi/hw/gralloc.gbm.so"
      llvm-strip --strip-unneeded "$abi/blob-probe" -o "$probes/$abi/blob-probe"
    done
  '';
  dontFixup = true;
  allowedReferences = [ ];
  meta = {
    description = "Waydroid GBM allocator with CPU-mappable Camera2 JPEG buffers";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

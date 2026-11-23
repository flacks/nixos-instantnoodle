{
  lib,
  pkgs,
  stdenv,
  fetchgit,
  fetchurl,
  runCommand,
  unzip,
  e2fsprogs,
  python3,
  clang,
  llvmPackages,
}:
let
  # AIDL is an x86_64 host tool. On a native ARM package set there is no
  # separate build-host package set, so instantiate the same pinned nixpkgs
  # explicitly for x86_64 and let only its generated tree cross to ARM.
  aidlHostPkgs =
    if stdenv.buildPlatform.isx86_64 then
      pkgs
    else
      import pkgs.path { system = "x86_64-linux"; };
  sources = lib.mapAttrs (_: spec: fetchgit (spec // { name = "source"; }))
    (builtins.fromJSON (builtins.readFile ./sources.json));
  archives = lib.mapAttrs (_: fetchurl)
    (builtins.fromJSON (builtins.readFile ./archives.json))
    // lib.mapAttrs (_: fetchurl)
      (builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json));
  ndk = runCommand "waydroid-gnss-aarch64-ndk-headers-r29" { nativeBuildInputs = [ unzip ]; } ''
    unzip -q ${archives.ndk} \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/aarch64-linux-android/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/include/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/lib/linux/libclang_rt.builtins-aarch64-android.a' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/lib/linux/aarch64/*'
    mkdir -p "$out"
    mv android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot "$out/sysroot"
    mv android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21 "$out/clang-resource"
  '';
  libraries = runCommand "waydroid-gnss-aarch64-link-libraries"
    {
      nativeBuildInputs = [ unzip e2fsprogs python3 ];
    }
    ''
      unzip -p ${archives.system} system.img > system.img
      unzip -p ${archives.vendor} vendor.img > vendor.img
      python3 ${./extract-libraries.py} system.img vendor.img "$out"
    '';
  # AIDL is an x86_64 host tool. Generate the frozen GNSS V2 NDK sources here
  # and pass only the generated tree to the native ARM HAL build.
  aidlSources = aidlHostPkgs.stdenvNoCC.mkDerivation {
    pname = "android.hardware.gnss-V2-ndk";
    version = "android-13.0.0_r75";
    dontUnpack = true;
    nativeBuildInputs = [ aidlHostPkgs.unzip ];
    buildPhase = ''
      runHook preBuild
      unzip -q ${archives.aidl} 'android-13/aidl' 'android-13/lib64/*'
      api=${sources.hardware_interfaces}/gnss/aidl/aidl_api/android.hardware.gnss/2
      mkdir -p generated/src generated/include
      test "$(cat "$api/.hash")" = fc957f1d3d261d065ff5e5415f2d21caa79c310f
      # The SDK binary names /lib64/ld-linux-x86-64.so.2, which does not
      # exist in the build sandbox.
      (cd "$api" && ${aidlHostPkgs.glibc}/lib/ld-linux-x86-64.so.2 \
        --library-path "$NIX_BUILD_TOP/android-13/lib64" "$NIX_BUILD_TOP/android-13/aidl" \
        --lang=ndk --structured --stability=vintf --version=2 \
        --hash=fc957f1d3d261d065ff5e5415f2d21caa79c310f --min_sdk_version=33 \
        -I . -o "$NIX_BUILD_TOP/generated/src" -h "$NIX_BUILD_TOP/generated/include" \
        $(find android -name '*.aidl'))
      runHook postBuild
    '';
    installPhase = ''
      cp -r generated "$out"
    '';
    dontFixup = true;
  };
in
stdenv.mkDerivation {
  pname = "waydroid-gnss-hal";
  version = "2026-11-23";
  dontUnpack = true;
  dontConfigure = true;
  # The HAL links Android bionic/binder for aarch64 and must compile on a
  # native ARM builder. Generation is a separate x86_64 passthru output.
  nativeBuildInputs = [
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    llvmPackages.llvm
    python3
  ];
  buildPhase = ''
    runHook preBuild
    cp ${./gnss-waydroid.cpp} gnss-waydroid.cpp
    cp ${./log-shim.h} log-shim.h
    cp ${./nmea.h} nmea.h
    cp ${./libcxx-compat.cpp} libcxx-compat.cpp
    mkdir libcxx-override
    cp ${./libcxx-override/__config_site} libcxx-override/__config_site
    mkdir -p source/frameworks
    ln -s ${sources.frameworks_native} source/frameworks/native
    ln -s ${ndk}/sysroot sysroot
    ln -s ${ndk}/clang-resource clang-resource
    ln -s ${libraries} link-libraries
    ln -s ${aidlSources} generated
    bash ${./build-android.sh}
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    $CXX -std=c++17 -Wall -Wextra -Werror -I. ${./nmea-test.cpp} -o nmea-test
    ./nmea-test
  '';
  installPhase = ''
    install -Dm755 build/android.hardware.gnss-service.waydroid \
      "$out/vendor/bin/hw/android.hardware.gnss-service.waydroid"
    install -Dm644 ${./android.hardware.gnss-service.waydroid.rc} \
      "$out/vendor/etc/init/android.hardware.gnss-service.waydroid.rc"
    install -Dm644 ${./android.hardware.gnss-service.waydroid.xml} \
      "$out/vendor/etc/vintf/manifest/android.hardware.gnss-service.waydroid.xml"
  '';
  dontFixup = true;
  allowedReferences = [ ];
  passthru.generatedSources = aidlSources;
  meta = {
    description = "Host-NMEA GNSS HAL for Waydroid on the OnePlus 8";
    license = lib.licenses.asl20;
    platforms = [ "aarch64-linux" ];
  };
}

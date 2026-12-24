{
  lib,
  stdenv,
  fetchgit,
  fetchurl,
  runCommand,
  buildEnv,
  bash,
  clang,
  llvmPackages,
  cmake,
  meson,
  ninja,
  pkg-config,
  flex,
  bison,
  openssl,
  jsoncpp,
  python3,
  unzip,
  e2fsprogs,
  autoconf,
  automake,
  libtool,
  gnumake,
  binutils,
  gnutar,
  xz,
  gzip,
  coreutils,
  wayland-scanner,
}:
let
  sources = lib.mapAttrs (_: spec: fetchgit (spec // { name = "source"; })) (
    builtins.fromJSON (builtins.readFile ./git-sources.json)
  );
  archives = lib.mapAttrs (_: spec: fetchurl spec) (
    builtins.fromJSON (builtins.readFile ./archives.json)
  );
  scanner = wayland-scanner.overrideAttrs (_: {
    version = "1.25.0";
    src = archives.wayland;
  });
  nativeTools = buildEnv {
    name = "waydroid-hwcomposer-native-tools";
    paths = [
      llvmPackages.clang-unwrapped
      llvmPackages.lld
      pkg-config
      cmake
      meson
      ninja
      flex
      bison
      python3
      autoconf
      automake
      libtool
      gnumake
      binutils
      gnutar
      xz
      gzip
      coreutils
    ];
  };
  ndk = runCommand "waydroid-android-ndk-headers-r29" { nativeBuildInputs = [ unzip ]; } ''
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
  linkLibraries =
    runCommand "waydroid-android-13-arm64-link-libraries"
      {
        nativeBuildInputs = [
          unzip
          e2fsprogs
          python3
        ];
      }
      ''
        unzip -p ${archives.system} system.img > system.img
        unzip -p ${archives.vendor} vendor.img > vendor.img
        python3 ${./extract-link-libraries.py} system.img vendor.img "$out"
      '';
in
assert lib.assertMsg stdenv.buildPlatform.isAarch64
  "Build the ARM Waydroid HWC on a native ARM builder";
stdenv.mkDerivation {
  pname = "waydroid-hwcomposer";
  version = "2026-10-16";
  dontUnpack = true;
  dontConfigure = true;
  nativeBuildInputs = [
    clang
    cmake
    ninja
    pkg-config
    flex
    bison
    python3
  ];
  buildInputs = [
    openssl
    jsoncpp
  ];
  buildPhase = ''
    runHook preBuild
    cp -r ${sources.hardware} source
    chmod -R u+w source
    patch -d source -p1 < ${./configure-size-change.patch}
    patch --fuzz=0 -d source -p1 < ${./calibrate-before-dispatch.patch}
    patch --fuzz=0 -d source -p1 < ${./follow-display-scale.patch}
    patch --fuzz=0 -d source -p1 < ${./retain-host-hidl-pool.patch}
    patch --fuzz=0 -d source -p1 < ${./async-full-ui.patch}
    mkdir prereqs dependency-sources
    ${lib.concatStringsSep "\n" (
      lib.mapAttrsToList (
        name: value:
        lib.optionalString (
          !builtins.elem name [
            "hardware"
            "reference"
          ]
        ) "ln -s ${value} prereqs/${name}"
      ) sources
    )}
    ln -s ${sources.reference}/build/hwcomposer reference
    ln -s ${ndk}/sysroot sysroot
    ln -s ${ndk}/clang-resource clang-resource
    ln -s ${linkLibraries} link-libraries
    ${lib.concatMapStringsSep "\n"
      (name: ''
        mkdir dependency-sources/${name}
        tar -xf ${archives.${name}} -C dependency-sources/${name}
      '')
      [
        "libffi"
        "wayland"
        "xkbcommon"
        "libdrm"
      ]
    }

    cmake -S ${sources.reference}/build/hidl-gen -B hidl-gen-build \
      -DCMAKE_BUILD_TYPE=Release -DWNV="$PWD/prereqs" \
      -DCMAKE_EXE_LINKER_FLAGS="-L${lib.getLib jsoncpp}/lib"
    cmake --build hidl-gen-build -j"$NIX_BUILD_CORES"
    mkdir -p prereqs/hidl-out
    roots=(-r "vendor.waydroid:$PWD/source/interfaces"
           -r "android.hidl:$PWD/prereqs/aosp_libhidl/transport"
           -r "android.hardware:$PWD/prereqs/aosp_hardware_interfaces")
    for package in vendor.waydroid.clipboard@1.0 \
      vendor.waydroid.display@1.0 vendor.waydroid.display@1.1 vendor.waydroid.display@1.2 \
      vendor.waydroid.task@1.0 vendor.waydroid.window@1.0 vendor.waydroid.window@1.1 \
      vendor.waydroid.window@1.2 android.hidl.base@1.0 android.hidl.manager@1.0 \
      android.hidl.manager@1.1 android.hidl.manager@1.2 android.hidl.memory@1.0 \
      android.hardware.graphics.common@1.0 android.hardware.graphics.common@1.1 \
      android.hardware.graphics.common@1.2 android.hardware.graphics.composer@2.1; do
      hidl-gen-build/hidl-gen -o prereqs/hidl-out -L c++-headers "''${roots[@]}" "$package"
    done
    cp ${./build-android.sh} build-android.sh
    substituteInPlace build-android.sh --replace-fail '@bash@' '${bash}/bin/bash'
    NATIVE_TOOLS=${nativeTools} SCANNER_PC=${lib.getDev scanner}/lib/pkgconfig \
      bash build-android.sh
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 ${./test-configure.py} source/hwcomposer/wayland-hwc.cpp
    python3 ${./test-display-scale.py} source/hwcomposer/wayland-hwc.cpp
    python3 ${./test-calibration.py} source/hwcomposer
    python3 ${./test-full-ui.py} source/hwcomposer
    runHook postCheck
  '';
  installPhase = ''
    mkdir -p "$out/lib/hw"
    ${llvmPackages.llvm}/bin/llvm-strip --strip-unneeded \
      -o "$out/lib/hw/hwcomposer.waydroid.so" build/hwc/hwcomposer.waydroid.so
  '';
  # This is an Android library, not a NixOS executable. Android resolves its
  # dependencies from the pinned system/vendor ABI; never inject host RPATHs.
  dontFixup = true;
  allowedReferences = [ ];
  passthru.androidArm64 = {
    inherit ndk;
    libraries = linkLibraries;
  };
  passthru.supportedImages =
    let
      baseline = builtins.fromJSON (builtins.readFile ./supported-images.json);
    in
    baseline // {
      "vendor.img" = [
        baseline."vendor.img"
        # The 2026-10-22 MAINLINE vendor retains the same HWC link libraries.
        "6dbf79ef655804c3f5d6eebbcac13108fe3bb8c2448bae4c04528a63920ff533"
      ];
    };
  meta = {
    description = "Waydroid Android display component with stable focus transitions";
    homepage = "https://github.com/waydroid/android_hardware_waydroid";
    license = with lib.licenses; [
      mit
      asl20
    ];
    platforms = [ "aarch64-linux" ];
  };
}

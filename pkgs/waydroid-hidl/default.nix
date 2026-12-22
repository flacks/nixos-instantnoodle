{
  lib,
  stdenv,
  callPackage,
  fetchFromGitHub,
  fetchgit,
  fetchurl,
  clang,
  cmake,
  ninja,
  pkg-config,
  bison,
  flex,
  openssl,
  jsoncpp,
  runCommand,
  e2fsprogs,
  unzip,
  llvmPackages,
  python3,
}:
let
  pins = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/git-sources.json);
  camera = builtins.fromJSON (builtins.readFile ../waydroid-camera-hal/sources.json);
  sources = lib.mapAttrs (_: spec: fetchgit (spec // { name = "source"; })) (
    pins // { inherit (camera) tinyxml2; }
  );
  unwinding = fetchgit {
    name = "source";
    url = "https://android.googlesource.com/platform/system/unwinding";
    rev = "85a883719a371674cdf6fd3859eca7008c9fb080";
    hash = "sha256-chlrN8bha8yL5woSwf3Sik4UHQxm3xnjt4XHYJB3R7Y=";
  };
  patches = fetchFromGitHub {
    owner = "waydroid";
    repo = "android_vendor_waydroid";
    rev = "4dced17d9528ba07f6a6eab11b78a8ed38a36067";
    hash = "sha256-OovUmhIvTvctAw7ocShHw17JWx2TcYBG4rbw+zyOiLw=";
  };
  lineage = fetchFromGitHub {
    owner = "LineageOS";
    repo = "android_system_libhidl";
    rev = "e4f4132ed6926d07d1945495deb732a79950c50a";
    hash = "sha256-ia+T7c2QY1VDX6sgPQzGeBCnQSOEL9btnkqFvVwh2Jg=";
  };
  patchDir = "${patches}/waydroid-patches/base-patches-33/system";
  linkSources = names: lib.concatMapStringsSep "\n" (n: "ln -s ${sources.${n}} prereqs/${n}") names;
  generator = stdenv.mkDerivation {
    pname = "waydroid-android13-hidl-gen";
    version = "1";
    src = sources.reference;
    sourceRoot = "source/build/hidl-gen";
    nativeBuildInputs = [
      clang
      cmake
      ninja
      pkg-config
      flex
      bison
    ];
    buildInputs = [
      openssl
      jsoncpp
    ];
    preConfigure = ''
      mkdir prereqs
      ${linkSources [
        "aosp_libhwbinder"
        "aosp_libbase"
        "aosp_fmtlib"
        "android_system_logging"
        "aosp_system_core"
      ]}
      cp -r ${sources.aosp_hidl} prereqs/aosp_hidl
      chmod -R u+w prereqs/aosp_hidl
      for p in ${patchDir}/tools/hidl/*.patch; do
        patch --fuzz=0 -p1 -d prereqs/aosp_hidl < "$p"
      done
      cmakeFlagsArray+=("-DWNV=$PWD/prereqs" "-DCMAKE_EXE_LINKER_FLAGS=-L${lib.getLib jsoncpp}/lib")
    '';
    installPhase = ''install -Dm755 hidl-gen "$out/bin/hidl-gen"'';
  };
  systemImage = fetchurl (builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json))
    .system;
  libraries =
    runCommand "waydroid-hidl-android13-arm64-link-libraries"
      {
        nativeBuildInputs = [
          unzip
          e2fsprogs
        ];
      }
      ''
        mkdir "$out"
        unzip -p ${systemImage} system.img > system.img
        for name in libc++ liblog libbase libutils libcutils libvndksupport libhidlbase; do
          debugfs -R "dump /system/lib64/$name.so $out/$name.so" system.img
          test -s "$out/$name.so"
        done
        echo "d3b6a1f72566da356eb0133fb8309c9d0ececd0749db6deec1dce465772b6e62  $out/libhidlbase.so" | sha256sum -c -
      '';
  inherit (callPackage ../waydroid-hwcomposer { }) androidArm64;
in
assert lib.assertMsg stdenv.buildPlatform.isAarch64 "Build the Waydroid service library on ARM64";
stdenv.mkDerivation {
  pname = "waydroid-hidl";
  version = "13-unstable-2026-11-07";
  dontUnpack = true;
  dontConfigure = true;
  nativeBuildInputs = [
    generator
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    llvmPackages.llvm
    python3
  ];
  buildPhase = ''
    mkdir prereqs
    ${linkSources [
      "aosp_libbase"
      "aosp_libcxx"
      "aosp_system_core"
      "android_system_logging"
      "aosp_fmq"
      "tinyxml2"
      "aosp_fmtlib"
    ]}
    ln -s ${unwinding}/libbacktrace/include prereqs/backtrace
    cp -r ${lineage} libhidl
    cp -r ${sources.aosp_libhwbinder} libhwbinder
    chmod -R u+w libhidl libhwbinder
    for part in libhidl libhwbinder; do
      for p in ${patchDir}/$part/*.patch; do
        patch --fuzz=0 -p1 -d "$part" < "$p"
      done
    done
    patch --fuzz=0 -p1 -d libhidl < ${./retain-manager.patch}
    ln -s ${androidArm64.ndk} ndk
    ln -s ${libraries} libs
    cp ${./decoder.c} decoder.c
    bash ${./build-android.sh}
  '';
  doCheck = true;
  checkPhase = ''
    python3 ${./test-lookup.py} libhidl/transport/ServiceManagement.cpp
    python3 ${./check-abi.py}
  '';
  outputs = [
    "out"
    "probe"
  ];
  installPhase = ''
    install -Dm644 libhidlbase.so "$out/lib64/libhidlbase.so"
    install -Dm755 decoder "$probe/bin/decoder"
  '';
  dontFixup = true;
  allowedReferences = [ ];
  passthru = { inherit generator libraries; };
  meta = {
    license = lib.licenses.asl20;
    platforms = [ "aarch64-linux" ];
  };
}

{
  lib,
  stdenv,
  fetchgit,
  fetchFromGitHub,
  fetchurl,
  runCommand,
  llvmPackages,
  unzip,
  e2fsprogs,
  python3,
  androidArm32,
  enableFhdProfile ? true,
  enableFrontProfile ? false,
  enableUhdProfile ? true,
}:
let
  specs = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/git-sources.json);
  av = fetchFromGitHub {
    owner = "LineageOS";
    repo = "android_frameworks_av";
    rev = "be55f7f915014b3bb42664af0458fcfffa153404";
    hash = "sha256-O0+IXOcfXKQmGMb5mudMzzsw5+ANfQojp8oIaLpjghc=";
  };
  cameraSources = builtins.fromJSON (builtins.readFile ../waydroid-camera-hal/sources.json);
  headers = lib.mapAttrs (_: spec: fetchgit (spec // { name = "source"; })) {
    inherit (specs)
      aosp_frameworks_native
      aosp_system_core
      aosp_libcxx
      android_system_logging
      aosp_libhardware
      aosp_libbase
      ;
    inherit (cameraSources) libyuv;
  };
  archives = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json);
  imageFiles =
    runCommand "waydroid-omx-arm32-build-inputs"
      {
        nativeBuildInputs = [
          unzip
          e2fsprogs
        ];
      }
      ''
        mkdir "$out"
        unzip -p ${fetchurl archives.vendor} vendor.img > vendor.img
        debugfs -R "dump /lib/libstagefright_softomx.so $out/libstagefright_softomx.so" vendor.img
        debugfs -R "dump /etc/media_codecs.xml $out/media_codecs.xml" vendor.img
        debugfs -R "dump /etc/media_profiles_V1_0.xml $out/media_profiles_V1_0.xml" vendor.img
        unzip -p ${fetchurl archives.system} system.img > system.img
        debugfs -R "dump /system/apex/com.android.vndk.current/lib/libstagefright_foundation.so $out/libstagefright_foundation.so" system.img
        debugfs -R "dump /system/lib/libnativewindow.so $out/libnativewindow.so" system.img
        for name in libstagefright_softomx.so libstagefright_foundation.so libnativewindow.so media_codecs.xml media_profiles_V1_0.xml; do test -s "$out/$name"; done
      '';
in
stdenv.mkDerivation {
  pname = "waydroid-venus-encoder";
  version = "1";
  src = ./.;
  nativeBuildInputs = [
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    llvmPackages.llvm
    python3
  ];
  dontConfigure = true;
  buildPhase = ''
    runHook preBuild
    mkdir prereqs
    ${lib.concatStringsSep "\n" (
      lib.mapAttrsToList (name: value: "ln -s ${value} prereqs/${name}") headers
    )}
    ln -s ${av} prereqs/frameworks_av
    export ANDROID_NDK=${androidArm32.ndk} ANDROID_LIBS=${androidArm32.libraries} OMX_LIBS=${imageFiles}
    bash build-android.sh
    python3 configure-codecs.py "${imageFiles}/media_codecs.xml" media_codecs.xml
    python3 configure-profiles.py "${imageFiles}/media_profiles_V1_0.xml" media_profiles_V1_0.xml ${lib.optionalString enableFhdProfile "--fhd"} ${lib.optionalString enableUhdProfile "--uhd"} ${lib.optionalString enableFrontProfile "--front-fhd"}
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 test-configure-profiles.py
    runHook postCheck
  '';
  installPhase = ''
    install -Dm644 libstagefrighthw.so "$out/lib/libstagefrighthw.so"
    install -Dm644 media_profiles_V1_0.xml "$out/etc/media_profiles_V1_0.xml"
    install -Dm644 media_codecs.xml "$out/etc/media_codecs.xml"
  '';
  dontFixup = true;
  allowedReferences = [ ];
  meta.license = lib.licenses.asl20;
}

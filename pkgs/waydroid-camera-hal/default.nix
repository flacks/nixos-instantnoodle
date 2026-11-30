{
  lib,
  callPackage,
  stdenv,
  fetchgit,
  fetchurl,
  runCommand,
  unzip,
  e2fsprogs,
  python3,
  clang,
  llvmPackages,
  cmake,
  ninja,
  pkg-config,
  flex,
  bison,
  openssl,
  jsoncpp,
  libyuv,
  libjpeg,
  rearVideo ? false,
  frontVideo ? false,
  rearStill ? false,
  hardwareEncoding ? false,
}:
let
  specs =
    (builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/git-sources.json))
    // (builtins.fromJSON (builtins.readFile ./sources.json));
  sources = lib.mapAttrs (_: spec: fetchgit (spec // { name = "source"; })) specs;
  archives = lib.mapAttrs (_: fetchurl) (
    builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json)
  );
  ndk = runCommand "android-camera-arm32-ndk-headers-r29" { nativeBuildInputs = [ unzip ]; } ''
    unzip -q ${archives.ndk} \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/include/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot/usr/lib/arm-linux-androideabi/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/include/*' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/lib/linux/libclang_rt.builtins-arm-android.a' \
      'android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21/lib/linux/arm/*'
    mkdir -p "$out"
    mv android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/sysroot "$out/sysroot"
    mv android-ndk-r29/toolchains/llvm/prebuilt/linux-x86_64/lib/clang/21 "$out/clang-resource"
  '';
  libraries =
    runCommand "android-camera-arm32-link-libraries"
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
        cp ${./test-elf.py} test-elf.py
        cp ${./extract-libraries.py} extract-libraries.py
        python3 test-elf.py
        python3 ${./extract-libraries.py} system.img vendor.img "$out"
        debugfs -R 'dump /etc/external_camera_config.xml external_camera_config.xml' vendor.img
        python3 ${../../system/mobile/waydroid-camera/config.py} external_camera_config.xml "$out/external_camera_config.xml"
      '';
  gralloc = callPackage ../waydroid-gralloc {
    cacheEncoderSurfaces = hardwareEncoding;
    inherit sources;
    androidArm32 = { inherit ndk libraries; };
    inherit (callPackage ../waydroid-hwcomposer { }) androidArm64;
  };
  generator = stdenv.mkDerivation {
    pname = "android-camera-hidl-gen";
    version = "13";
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
      ${lib.concatStringsSep "\n" (
        lib.mapAttrsToList (name: value: "ln -s ${value} prereqs/${name}") sources
      )}
      cmakeFlagsArray+=("-DWNV=$PWD/prereqs" "-DCMAKE_EXE_LINKER_FLAGS=-L${lib.getLib jsoncpp}/lib")
    '';
    installPhase = ''install -Dm755 hidl-gen "$out/bin/hidl-gen"'';
  };
in
assert lib.assertMsg (!rearStill || rearVideo) "The rear still HAL requires a planar rear relay.";
assert lib.assertMsg stdenv.buildPlatform.isAarch64
  "Compile Android camera code only on a native ARM builder";
stdenv.mkDerivation {
  pname = "waydroid-camera-hal";
  version = "2026-10-18";
  dontUnpack = true;
  dontConfigure = true;
  nativeBuildInputs = [
    llvmPackages.clang-unwrapped
    llvmPackages.lld
    llvmPackages.llvm
    python3
  ];
  buildPhase = ''
    mkdir prereqs source build
    ${lib.concatStringsSep "\n" (
      lib.mapAttrsToList (name: value: "ln -s ${value} prereqs/${name}") sources
    )}
    cp -r ${sources.aosp_hardware_interfaces}/camera source/
    chmod -R u+w source
    patch -d source -p1 < ${./front-camera.patch}
    ${lib.optionalString rearVideo "patch --fuzz=0 -d source -p1 < ${./planar-rear.patch}"}
    ${lib.optionalString rearVideo "cp ${./nv12-output.h} source/camera/device/3.4/default/nv12-output.h"}
    ${lib.optionalString rearVideo ''
      patch --fuzz=0 -d source -p1 < ${./rear-zoom.patch}
      cp ${./zoom.h} source/camera/device/3.4/default/zoom.h
    ''}
    ${lib.optionalString hardwareEncoding "patch --fuzz=0 -d source -p1 < ${./front-recording.patch}"}
    ${lib.optionalString frontVideo "patch --fuzz=0 -d source -p1 < ${./front-planar.patch}"}
    ${lib.optionalString rearStill "patch --fuzz=0 -d source -p1 < ${./rear-still.patch}"}
    patch --fuzz=0 -d source -p1 < ${./lens-optics.patch}
    cp ${./profile.h} source/camera/device/3.4/default/profile.h
    cp ${./control.h} source/camera/device/3.4/default/control.h
    cp ${./focus-client.h} source/camera/device/3.4/default/focus-client.h
    ln -s ${ndk}/sysroot sysroot
    ln -s ${ndk}/clang-resource clang-resource
    ln -s ${libraries} link-libraries
    mkdir generated
    roots=(-r "android.hidl:$PWD/prereqs/aosp_libhidl/transport"
           -r "android.hardware:$PWD/prereqs/aosp_hardware_interfaces")
    for package in android.hidl.base@1.0 android.hidl.manager@1.0 android.hidl.manager@1.1 android.hidl.manager@1.2 android.hidl.memory@1.0 \
      android.hardware.camera.common@1.0 android.hardware.camera.device@3.2 android.hardware.camera.device@3.3 android.hardware.camera.device@3.4 \
      android.hardware.camera.provider@2.4 android.hardware.graphics.common@1.0 android.hardware.graphics.common@1.1 android.hardware.graphics.common@1.2 \
      android.hardware.graphics.mapper@2.0 android.hardware.graphics.mapper@2.1 android.hardware.graphics.mapper@3.0 android.hardware.graphics.mapper@4.0; do
      ${generator}/bin/hidl-gen -o generated -L c++-headers "''${roots[@]}" "$package"
    done
    bash ${./build-android.sh}
  '';
  installPhase = ''
    for abi in lib lib64; do
      install -Dm644 ${gralloc}/"$abi/hw/gralloc.gbm.so" "$out/$abi/hw/gralloc.gbm.so"
    done
    install -Dm644 build/camera.device@3.4-external-impl.so "$out/lib/camera.device@3.4-external-impl.so"
    install -Dm644 ${libraries}/external_camera_config.xml "$out/etc/external_camera_config.xml"
    ${lib.optionalString hardwareEncoding ''
      python3 ${./camcorder-camera-ids.py} ${libraries}/external_camera_config.xml "$out/etc/external_camera_config.xml"
    ''}
  '';
  doCheck = true;
  checkPhase = ''
    $CXX -std=c++17 -Wall -Wextra -Werror -I${./.} ${./profile-test.cpp} -o profile-test
    ./profile-test
    $CXX -std=c++17 -Wall -Wextra -Werror -I${./.} ${./control-test.cpp} -o control-test
    ./control-test
    $CXX -std=c++17 -Wall -Wextra -Werror -I${./.} ${./client-test.cpp} -o client-test
    ./client-test
    python3 ${./.}/test-camcorder-camera-ids.py
    ${lib.optionalString hardwareEncoding ''
      $CXX -std=c++17 -Wall -Wextra -Werror -I${lib.getDev libjpeg}/include -I${lib.getDev libyuv}/include \
        ${./front-scale-test.cpp} -L${lib.getLib libjpeg}/lib -ljpeg -L${lib.getLib libyuv}/lib -lyuv -o front-scale-test
      ./front-scale-test
    ''}
    ${lib.optionalString rearVideo ''
      $CXX -std=c++17 -Wall -Wextra -Werror -I${./.} ${./zoom-test.cpp} -o zoom-test
      ./zoom-test
      $CXX -std=c++17 -Wall -Wextra -Werror -I${./.} -I${lib.getDev libyuv}/include \
        ${./nv12-output-test.cpp} -L${lib.getLib libyuv}/lib -lyuv -o nv12-output-test
      ./nv12-output-test
    ''}
    python3 - <<'PY'
    from pathlib import Path
    data = Path('build/camera.device@3.4-external-impl.so').read_bytes()
    assert data[:7] == b'\x7fELF\x01\x01\x01' and int.from_bytes(data[18:20], 'little') == 40
    PY
  '';
  dontFixup = true;
  allowedReferences = [ ];
  passthru.gralloc = gralloc;
  passthru.androidArm32 = { inherit ndk libraries; };
  passthru.supportedImages =
    let
      original = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/supported-images.json);
    in
    [
      original
      # The graphics refresh preserves the camera provider and its link libraries.
      (original // { "vendor.img" = "6dbf79ef655804c3f5d6eebbcac13108fe3bb8c2448bae4c04528a63920ff533"; })
    ];
  meta = {
    description = "Source-built Android external camera HAL for the OnePlus 8";
    license = lib.licenses.asl20;
    platforms = [ "aarch64-linux" ];
  };
}

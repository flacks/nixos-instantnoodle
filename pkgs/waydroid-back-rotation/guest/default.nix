# Build only for the pinned Waydroid development image. Nothing here signs
# release images. The APK is the sole output copied to the guest.
{ pkgs }:
let
  archives = builtins.fromJSON (builtins.readFile ../../waydroid-hwcomposer/archives.json);
  images = builtins.fromJSON (builtins.readFile ../../waydroid-hwcomposer/supported-images.json);
  build = "https://raw.githubusercontent.com/LineageOS/android_build/f3bb11d8739b84a311a40a3069dc4cfca688be22";
  testFile =
    name: hash:
    pkgs.fetchurl {
      url = "${build}/target/product/security/${name}";
      inherit hash;
    };
  # Public Android development test fixtures, as used by the reference build.
  platform = testFile "platform.x509.pem" "sha256-mDfeAo9GDDXMjT+kXxTuzOMPb7/kuT05mu8ay4DCDRQ=";
  testKey = testFile "platform.pk8" "sha256-GtjvVWhw7bcPaanTwRJUTAfeUWK6RA2E0z+LsMWWKHU=";
  maven =
    file: hash:
    pkgs.fetchurl {
      url = "https://repo.maven.apache.org/maven2/${file}";
      inherit hash;
    };
  classpath = pkgs.lib.concatStringsSep ":" [
    (pkgs.fetchurl {
      url = "https://dl.google.com/dl/android/maven2/com/android/tools/smali/smali-dexlib2/3.0.10/smali-dexlib2-3.0.10.jar";
      hash = "sha256-aI3uakaWKk3Rd0tkvpJlNLC2UEv9XVyficD1ryhPUME=";
    })
    (maven "com/google/guava/guava/31.1-android/guava-31.1-android.jar" "sha256-Mqwu1wnZbSeLXS4+XOoXj6STmTnFJftkdTLwEzCNswk=")
    (maven "com/google/guava/failureaccess/1.0.1/failureaccess-1.0.1.jar" "sha256-oXHuTHNN0tqDfksWvp30Zhr6typBra8x64Tf2vk2yiY=")
    (maven "com/google/code/findbugs/jsr305/3.0.2/jsr305-3.0.2.jar" "sha256-dmrSoHg/JoeWLIrXTO7MOKKLn3Ki0IXuQ4t4E+ko0Mc=")
  ];
in
pkgs.runCommand "waydroid-systemui-back-20260927"
  {
    nativeBuildInputs = with pkgs; [
      apksigner
      e2fsprogs
      jdk_headless
      python3
      unzip
    ];
  }
  ''
    set -eu
    unzip -p ${pkgs.fetchurl archives.system} system.img >system.img
    echo '${images."system.img"}  system.img' | sha256sum -c -
    debugfs -R 'dump /system/system_ext/priv-app/SystemUI/SystemUI.apk original.apk' system.img
    echo 'cfd004cabd71e43930b584faf2f754cbbee9c1febe5ea3e0a142e3400537ea26  original.apk' | sha256sum -c -
    echo '618d89d37dabfbd1ece403babf3e3f734713de12287c8444a20a9d728c76df00  ${../refresh-back-bounds.patch}' | sha256sum -c -
    unzip -p original.apk classes.dex >classes.dex
    cp ${./RefreshBack.java} RefreshBack.java
    export CLASSPATH=".:${classpath}"
    javac RefreshBack.java
    if java RefreshBack /dev/null bad.dex 2>negative; then exit 1; fi
    grep -Fq "unsupported System UI DEX" negative
    test ! -e bad.dex
    java -Xmx2g RefreshBack classes.dex fixed.dex
    echo '808dd18c217560fca0318b3b5ddfe84f122c39ea133a1231b5c154bd073074ba  fixed.dex' | sha256sum -c -
    python3 -IB ${./package.py} prepare
    apksigner sign --key ${testKey} --cert ${platform} --min-sdk-version 33 \
      --v1-signing-enabled false --v2-signing-enabled false \
      --v3-signing-enabled true --v4-signing-enabled false \
      --out SystemUI.apk unsigned.apk
    for apk in original.apk SystemUI.apk; do
      apksigner verify --verbose --print-certs "$apk" >signers
      grep -Fx 'Number of signers: 1' signers
      grep -Fx 'Verified using v3 scheme (APK Signature Scheme v3): true' signers
      grep -Ex '(Signer #1|V3[.]0 Signer:) certificate SHA-256 digest: c8a2e9bccf597c2fb6dc66bee293fc13f2fc47ec77bc6b2b0d52c11f51192ab8' signers
    done
    python3 -IB ${./package.py} verify
    sha256sum SystemUI.apk
    echo '737b73ccac5f9d8bc0734aafa1f4ad9fbda5c3db74b8dcb9af2e295a22b1e97c  SystemUI.apk' | sha256sum -c -
    install -Dm644 SystemUI.apk "$out/SystemUI/SystemUI.apk"
  ''

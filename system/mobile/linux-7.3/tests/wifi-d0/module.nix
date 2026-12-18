base:
let
  kernel = import ../wifi-retention.nix base;
  target = /nix/store/zjhcsd9fbsdkhhjfqgi6x464n0g4pr4q-linux-oneplus8-voice-7.3.7;
  exports = builtins.path {
    path = target + "/Module.symvers";
    name = "wifi-retention-exports";
    recursive = false;
    sha256 = "f525c4710925a0facffcabe9829a571c8a707a701965090ad969567ff902e35a";
  };
in assert kernel.drvPath == "/nix/store/wxvdicn1yvq6wnkac1ky47ki2xzawnyr-linux-oneplus8-voice-7.3.7.drv";
(kernel.overrideAttrs (old: {
  pname = "oneplus8-wifi-d0";
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    set -euo pipefail
    cd "$buildRoot"
    echo '25a264c43c671f2797483496ccb19ee24972dcc4521825772294cfcfe4af9d9e  .config' | sha256sum -c
    test "$(cat include/config/kernel.release)" = 7.3.7
    cp ${exports} Module.symvers
    radio="$buildRoot/../drivers/net/wireless/ath/ath11k"
    moduleDir="$TMPDIR/ath11k"
    mkdir -p "$moduleDir"
    cp "$radio"/{*.h,pci.c,mhi.c} "$moduleDir/"
    cp "$radio/../spectral_common.h" "$TMPDIR/"
    cd "$moduleDir"
    echo 'ec5c7e12c4c04a836caeeb9975028541b4f98aabb5424e5453ae586d2849239c  pci.c' | sha256sum -c
    echo '9b15123a60bd0dbe7a027ea724e7eb97492269fc36f42f0e5fec92f47b412665  mhi.c' | sha256sum -c
    patch --fuzz=0 -p6 < ${./keep-d0.patch}
    echo '84b49c54a1c93f8a1188a6f533d59ce3014a4333190c94bf352e5aeedc9cc9b6  pci.c' | sha256sum -c
    grep -Fx 'ath11k_pci-y += mhi.o pci.o' "$radio/Makefile"
    printf '%s\n' 'obj-m := ath11k_pci.o' 'ath11k_pci-y += mhi.o pci.o' >Kbuild
    cd "$buildRoot"
    make $makeFlags "''${makeFlagsArray[@]}" M="$moduleDir" KCFLAGS=-Werror modules
  '';
  installPhase = ''
    install -Dm644 "$TMPDIR/ath11k/ath11k_pci.ko" "$out/ath11k_pci.ko"
    install -m644 "$TMPDIR/ath11k/.pci.o.cmd" "$out/build-command"
    install -m644 "$TMPDIR/ath11k/pci.c" "$TMPDIR/ath11k/mhi.c" "$buildRoot/.config" "$out/"
    mv "$out/.config" "$out/build.config"
  '';
  postInstall = "";
  dontStrip = true;
  dontPatchELF = true;
})).drvPath

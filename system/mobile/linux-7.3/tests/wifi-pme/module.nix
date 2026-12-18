base:
let
  kernel = import ../wifi-retention.nix base;
  src = builtins.path { path = ./wifi_pme_observer.c; name = "wifi_pme_observer.c"; };
  target = /nix/store/zjhcsd9fbsdkhhjfqgi6x464n0g4pr4q-linux-oneplus8-voice-7.3.7;
  exports = builtins.path {
    path = target + "/Module.symvers";
    name = "wifi-retention-exports";
    recursive = false;
    sha256 = "f525c4710925a0facffcabe9829a571c8a707a701965090ad969567ff902e35a";
  };
in assert kernel.drvPath == "/nix/store/wxvdicn1yvq6wnkac1ky47ki2xzawnyr-linux-oneplus8-voice-7.3.7.drv";
(kernel.overrideAttrs (old: {
  pname = "oneplus8-pme-observer";
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    set -euo pipefail
    cd "$buildRoot"
    echo '25a264c43c671f2797483496ccb19ee24972dcc4521825772294cfcfe4af9d9e  .config' | sha256sum -c
    test "$(cat include/config/kernel.release)" = 7.3.7
    cp ${exports} Module.symvers
    moduleDir="$TMPDIR/pme-observer"
    mkdir -p "$moduleDir"
    cp ${src} "$moduleDir/wifi_pme_observer.c"
    cat >"$moduleDir/Kbuild" <<'KBUILD'
    obj-m := wifi_pme_observer.o
    KBUILD
    make $makeFlags "''${makeFlagsArray[@]}" M="$moduleDir" KCFLAGS=-Werror modules
    cp "$moduleDir/.wifi_pme_observer.o.cmd" "$moduleDir/build-command"
  '';
  installPhase = ''
    install -Dm644 "$TMPDIR/pme-observer/wifi_pme_observer.ko" "$out/wifi_pme_observer.ko"
    install -m644 "$TMPDIR/pme-observer/build-command" "$out/build-command"
    install -m644 "$buildRoot/.config" "$out/build.config"
  '';
  postInstall = "";
  dontStrip = true;
  dontPatchELF = true;
})).drvPath

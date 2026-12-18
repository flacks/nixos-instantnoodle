{ fixTailroom, separateWake ? false, separateIrqs ? false }:
assert !(separateWake && separateIrqs);
assert !separateIrqs || fixTailroom;
assert !separateWake || fixTailroom;
base:
let
  kernel = import ../wifi-retention.nix base;
  target = /nix/store/d5sd2zss628vgyz8mjpqvjyrlc7qf8l9-linux-oneplus8-voice-7.3.7;
  config = builtins.path {
    path = target + "/build.config";
    name = "wifi-retention-config";
    recursive = false;
    sha256 = "25a264c43c671f2797483496ccb19ee24972dcc4521825772294cfcfe4af9d9e";
  };
  exports = builtins.path {
    path = target + "/Module.symvers";
    name = "wifi-retention-exports";
    recursive = false;
    sha256 = "f525c4710925a0facffcabe9829a571c8a707a701965090ad969567ff902e35a";
  };
in
assert
  kernel.drvPath == "/nix/store/wxvdicn1yvq6wnkac1ky47ki2xzawnyr-linux-oneplus8-voice-7.3.7.drv";
(kernel.overrideAttrs (old: {
  pname = "oneplus8-wifi-deferred";
  postPatch = old.postPatch + ''
    patch --fuzz=0 -p1 < ${../wifi-recovery/station-recovery.patch}
    patch --fuzz=0 -p1 < ${./after-thaw.patch}
  '' + (if fixTailroom then ''
    patch --fuzz=0 -p1 < ${./tailroom.patch}
  '' else "") + (if separateWake then ''
    patch --fuzz=0 -p1 < ${./wake-gap.patch}
  '' else if separateIrqs then ''
    patch --fuzz=0 -p1 < ${./irq-gap.patch}
  '' else "");
  # The production chain compares .config to each earlier complete kernel.
  # This isolated rebuild uses the exact config of the verified RAM kernel.
  # Retain all option assertions and reject unexpected comparisons.
  postConfigure =
    let
      lines = builtins.filter builtins.isString (builtins.split "\n" old.postConfigure);
      comparison =
        line:
        builtins.match ''cmp "\$buildRoot/\.config" /nix/store/[a-z0-9]{32}-linux(-oneplus8-voice)?-7\.3\.7/build\.config'' line
        != null;
      checks = builtins.filter (line: !comparison line) lines;
    in
    assert builtins.length lines - builtins.length checks == 4;
    ''cmp "$buildRoot/.config" ${config}'' + "\n" + builtins.concatStringsSep "\n" checks;
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    set -euo pipefail
    cd "$buildRoot"
    echo '25a264c43c671f2797483496ccb19ee24972dcc4521825772294cfcfe4af9d9e  .config' | sha256sum -c
    test "$(cat include/config/kernel.release)" = 7.3.7
    cp ${exports} Module.symvers
    grep -qx CONFIG_MAC80211=m .config
    grep -qx CONFIG_ATH11K=m .config
    sourceDir="$buildRoot/.."
    moduleDir="$TMPDIR/wifi"
    mkdir -p "$moduleDir/ath11k"
    cp -r "$sourceDir/net/mac80211" "$moduleDir/"
    radio="$sourceDir/drivers/net/wireless/ath/ath11k"
    cp "$radio"/{*.h,*.c} "$moduleDir/ath11k/"
    cp "$radio/../spectral_common.h" "$moduleDir/"
    sed '/^obj-$(CONFIG_ATH11K_AHB)/,$d' "$radio/Makefile" >"$moduleDir/ath11k/Kbuild"
    echo "obj-m += mac80211/ ath11k/" >"$moduleDir/Kbuild"
    awk '$3 != "drivers/net/wireless/ath/ath11k/ath11k" && $3 != "net/mac80211/mac80211"' Module.symvers >exports
    mv exports Module.symvers
    make $makeFlags "''${makeFlagsArray[@]}" M="$moduleDir" KCFLAGS=-Werror modules
  '';
  installPhase = ''
    cd "$TMPDIR/wifi"
    install -Dm644 -t "$out" ath11k/ath11k.ko mac80211/mac80211.ko Module.symvers Kbuild
    install -Dm644 -t "$out/ath11k" ath11k/.{wow,core,mac}.o.cmd ath11k/{wow.c,core.c,core.h,mac.c}
    install -Dm644 -t "$out/mac80211" mac80211/.{util,iface,pm,main}.o.cmd mac80211/{main.c,util.c,iface.c,pm.c,ieee80211_i.h}
    install -m644 "$buildRoot/../include/net/mac80211.h" "$out/mac80211.h"
    install -m644 "$buildRoot/.config" "$out/build.config"
  '' + (if fixTailroom then ''
    install -Dm644 -t "$out/mac80211" mac80211/.key.o.cmd mac80211/key.c
  '' else "");
  postInstall = "";
  dontStrip = true;
  dontPatchELF = true;
})).drvPath

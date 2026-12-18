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
  pname = "oneplus8-wifi-recovery";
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
    radio="$buildRoot/../drivers/net/wireless/ath/ath11k"
    moduleDir="$TMPDIR/ath11k"
    mkdir -p "$moduleDir"
    cp "$radio"/{*.h,*.c} "$moduleDir/"
    cp "$radio/../spectral_common.h" "$TMPDIR/"
    cd "$moduleDir"
    echo '48e9e5c57ab13b8d179ab921fa494d1a24c4a0065c95cc82481c46c1c18b1920  core.c' | sha256sum -c
    echo 'dd61a9f715afbfd1bfc6b514be577c22bd8f81846472e96684d3133055c53e5e  core.h' | sha256sum -c
    echo 'f5b8c4a6f32c42e8ff635b511f81e87163dd52b6900abd67f70fe80c14769b0a  mac.c' | sha256sum -c
    echo 'ed23c04199c5b69a5b00850aab432a57295ce9b0c1f8188e2cb5d77e1385b7ae  wow.c' | sha256sum -c
    patch --fuzz=0 -p6 < ${./station-recovery.patch}
    sed '/^obj-$(CONFIG_ATH11K_AHB)/,$d' "$radio/Makefile" >Kbuild
    cd "$buildRoot"
    awk '$3 != "drivers/net/wireless/ath/ath11k/ath11k"' Module.symvers >exports
    mv exports Module.symvers
    make $makeFlags "''${makeFlagsArray[@]}" M="$moduleDir" KCFLAGS=-Werror modules
  '';
  installPhase = ''
    cd "$TMPDIR/ath11k"
    install -Dm644 ath11k.ko "$out/ath11k.ko"
    install -m644 .{wow,core,mac}.o.cmd {core.c,core.h,wow.c,mac.c} Module.symvers Kbuild "$out/"
    install -m644 "$buildRoot/.config" "$out/build.config"
  '';
  postInstall = "";
  dontStrip = true;
  dontPatchELF = true;
})).drvPath

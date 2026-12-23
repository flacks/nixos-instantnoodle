# Development handset trial only. No reference from system packages.
{ pkgs }:
let
  archives = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/archives.json);
  images = builtins.fromJSON (builtins.readFile ../waydroid-hwcomposer/supported-images.json);
in
pkgs.runCommand "waydroid-surfaceflinger-trial-20260927"
  {
    nativeBuildInputs = with pkgs; [
      unzip
      e2fsprogs
      python3
      llvmPackages.llvm
      llvmPackages.lld
      qemu-user
    ];
  }
  ''
    unzip -p ${pkgs.fetchurl archives.system} system.img > system.img
    echo '${images."system.img"}  system.img' | sha256sum -c -
    debugfs -R 'dump /system/bin/surfaceflinger original' system.img
    llvm-mc -triple=aarch64-linux-android -filetype=obj ${./guard.s} -o guard.o
    llvm-objcopy --dump-section=.text=guard.bin guard.o
    llvm-mc -triple=aarch64-linux-android -filetype=obj ${./guard-ids.s} -o ids.o
    llvm-objcopy --dump-section=.text=ids.bin ids.o
    patch_image() { python3 -IB ${./guard-image.py} "$@"; }
    if patch_image guard.bin guard.bin ids.bin bad; then exit 1; fi
    if patch_image original original ids.bin bad; then exit 1; fi
    if patch_image original guard.bin guard.bin bad; then exit 1; fi
    head -c 56 original > wrong.bin
    if patch_image original wrong.bin ids.bin bad; then exit 1; fi
    head -c 208 original > wrong.bin
    if patch_image original guard.bin wrong.bin bad; then exit 1; fi
    test ! -e bad
    patch_image original guard.bin ids.bin guarded
    bash ${./replay.sh} ${./replay.s} ${./replay-ids.s}
    install -Dm755 guarded "$out/bin/surfaceflinger"
  ''

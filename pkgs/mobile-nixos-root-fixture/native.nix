{
  lib,
  stdenv,
  runCommand,
  closureInfo,
  writeShellScriptBin,
  python3,
  squashfsTools,
  cryptsetup,
  util-linux,
  systemd,
  callPackage,
  mruby,
  nixpkgsSource,
  mobileSource,
}:
let
  # Use normal NixOS stage 2, with an externally supplied kernel. The runner
  # supplies container API filesystems; boot.isContainer deliberately stays false.
  guest = import "${nixpkgsSource}/nixos/lib/eval-config.nix" {
    system = stdenv.hostPlatform.system;
    modules = [
      ./guest.nix
      ({ lib, pkgs, ... }: {
        boot.kernel.enable = false;
        boot.initrd.enable = false;
        # The supplied host kernel's module loader is outside this fixture.
        boot.modprobeConfig.enable = false;
        systemd.services.mobile-root-proof.serviceConfig.ExecStart =
          lib.mkForce "${pkgs.python3}/bin/python3 -I ${./native-proof.py} ${./proof.py}";
      })
    ];
  };
  generation = guest.config.system.build.toplevel;
  closure = closureInfo { rootPaths = [ generation ]; };
  image =
    runCommand "mobile-native-root-fixture-image"
      {
        nativeBuildInputs = [
          python3
          squashfsTools
          cryptsetup
        ];
        fixtureSystem = generation;
        inherit closure;
      }
      ''
        python3 -I ${./build.py} "$out"
      '';
  executable = callPackage ../mobile-boot-trust-test/exec.nix { inherit mobileSource; };
  child = runCommand "mobile-native-switchroot-child" { nativeBuildInputs = [ mruby ]; } ''
    mkdir -p $out
    cat ${../mobile-boot-trust-test/stage1-prelude.rb} \
      ${mobileSource}/boot/lib/00-monkey_patches/file.rb \
      ${mobileSource}/boot/init/tasks/switch_root.rb \
      ${../mobile-boot-trust-test/selection.rb} ${./native-child.rb} > $out/child.rb
    mrbc -g -o $out/child.mrb $out/child.rb
  '';
  test = writeShellScriptBin "mobile-native-switchroot-test" ''
    test "$#" = 0 || exit 2
    export PATH=${
      lib.makeBinPath [
        util-linux
        cryptsetup
        systemd
      ]
    }
    exec unshare --mount --propagation private \
      ${python3}/bin/python3 -I ${./native-test.py} \
      ${image} ${executable.runtime} ${child}/child.mrb
  '';
in
assert !guest.config.boot.kernel.enable && !guest.config.boot.initrd.enable;
assert !guest.config.boot.isContainer;
test.overrideAttrs (_: {
  passthru = {
    inherit
      image
      generation
      closure
      child
      ;
    inherit (executable) runtime;
  };
})

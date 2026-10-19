{
  lib,
  runCommand,
  closureInfo,
  writeShellScriptBin,
  python3,
  squashfsTools,
  cryptsetup,
  qemu_kvm,
  nixpkgsSource,
  extraModules ? [ ],
}:
let
  guest = import "${nixpkgsSource}/nixos/lib/eval-config.nix" {
    system = "x86_64-linux";
    modules = [ ./guest.nix ] ++ extraModules;
  };
  system = guest.config.system.build.toplevel;
  closure = closureInfo { rootPaths = [ system ]; };
  image =
    runCommand "mobile-nixos-root-fixture-image"
      {
        nativeBuildInputs = [
          python3
          squashfsTools
          cryptsetup
        ];
        fixtureSystem = system;
        inherit closure;
      }
      ''
        python3 -I ${./build.py} "$out"
      '';
  test = writeShellScriptBin "mobile-nixos-root-fixture-test" ''
    test "$#" = 0 || exit 2
    export PATH=${lib.makeBinPath [ qemu_kvm ]}
    exec ${python3}/bin/python3 -I ${./test.py} ${image} \
      ${guest.config.system.build.kernel}/${guest.config.system.boot.loader.kernelFile} \
      ${guest.config.system.build.initialRamdisk}/initrd ${./vm.py}
  '';
in
test.overrideAttrs (_: {
  passthru = {
    inherit image system closure;
    inherit (guest.config.system.build) kernel initialRamdisk;
  };
})

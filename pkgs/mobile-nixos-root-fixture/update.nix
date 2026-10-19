{
  lib,
  callPackage,
  runCommand,
  writeShellScriptBin,
  python3,
  qemu_kvm,
  android-tools,
  openssl,
  nixpkgsSource,
}:
let
  rootA = callPackage ./default.nix {
    inherit nixpkgsSource;
    extraModules = [ ./state-guest.nix ];
  };
  rootB = callPackage ./default.nix {
    inherit nixpkgsSource;
    extraModules = [
      ./state-guest.nix
      { environment.etc."mobile-update-epoch".text = "43\n"; }
    ];
  };
  verifier = callPackage ../mobile-boot-trust-test/verifier.nix {
    largeStage2 = true;
    sealedHandoff = true;
  };
  fixtures =
    runCommand "mobile-nixos-update-fixtures"
      {
        nativeBuildInputs = [
          python3
          android-tools
          openssl
        ];
      }
      ''
        python3 -I ${./update-build.py} "$out" ${./avb-build.py} ${./vm.py} \
          ${rootA.kernel}/bzImage ${rootA.image} ${rootA.initialRamdisk}/initrd \
          ${rootB.image} ${rootB.initialRamdisk}/initrd
      '';
  test = writeShellScriptBin "mobile-nixos-update-fixture-test" ''
    test "$#" = 0 || exit 2
    export PATH=${lib.makeBinPath [ qemu_kvm ]}
    exec ${python3}/bin/python3 -I ${./update-test.py} \
      ${fixtures} ${verifier}/bin/verify ${./vm.py} ${./handoff.py} ${./update-install.py}
  '';
in
test.overrideAttrs (_: {
  passthru = {
    inherit
      rootA
      rootB
      fixtures
      verifier
      ;
  };
})

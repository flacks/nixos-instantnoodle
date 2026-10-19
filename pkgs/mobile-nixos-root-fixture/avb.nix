{
  lib,
  callPackage,
  runCommand,
  writeShellScriptBin,
  python3,
  android-tools,
  openssl,
  qemu_kvm,
  nixpkgsSource,
  rootFixture ? null,
}:
let
  root =
    if rootFixture == null then callPackage ./default.nix { inherit nixpkgsSource; } else rootFixture;
  verifier = callPackage ../mobile-boot-trust-test/verifier.nix {
    largeStage2 = true;
    sealedHandoff = true;
  };
  smallVerifier = callPackage ../mobile-boot-trust-test/verifier.nix { };
  fixtures =
    runCommand "mobile-nixos-root-avb-fixtures"
      {
        nativeBuildInputs = [
          python3
          android-tools
          openssl
        ];
      }
      ''
        python3 -I ${./avb-build.py} "$out" ${root.image} \
          ${root.kernel}/bzImage ${root.initialRamdisk}/initrd ${./vm.py}
      '';
  test = writeShellScriptBin "mobile-nixos-root-avb-test" ''
    test "$#" = 0 || exit 2
    export PATH=${lib.makeBinPath [ qemu_kvm ]}
    exec ${python3}/bin/python3 -I ${./avb-test.py} \
      ${fixtures} ${verifier}/bin/verify ${smallVerifier}/bin/verify ${./vm.py} ${./handoff.py}
  '';
in
test.overrideAttrs (_: {
  passthru = {
    inherit
      fixtures
      verifier
      smallVerifier
      root
      ;
  };
})

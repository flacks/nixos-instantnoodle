{
  lib,
  callPackage,
  writeShellScriptBin,
  python3,
  qemu_kvm,
  nixpkgsSource,
}:
let
  root = callPackage ./default.nix {
    inherit nixpkgsSource;
    extraModules = [ ./state-guest.nix ];
  };
  avb = callPackage ./avb.nix {
    inherit nixpkgsSource;
    rootFixture = root;
  };
  test = writeShellScriptBin "mobile-nixos-state-fixture-test" ''
    test "$#" = 0 || exit 2
    export PATH=${lib.makeBinPath [ qemu_kvm ]}
    exec ${python3}/bin/python3 -I ${./state-test.py} \
      ${avb.fixtures} ${avb.verifier}/bin/verify ${./vm.py} ${./handoff.py}
  '';
in
test.overrideAttrs (_: {
  passthru = { inherit root avb; };
})

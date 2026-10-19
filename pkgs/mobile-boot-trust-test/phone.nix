{
  callPackage,
  writeShellScriptBin,
  python3,
}:
let
  verifier = callPackage ./verifier.nix {
    largeStage2 = true;
    sealedHandoff = true;
    phoneSizedBoot = true;
  };
  smallVerifier = callPackage ./verifier.nix {
    largeStage2 = true;
    sealedHandoff = true;
  };
  test = writeShellScriptBin "mobile-phone-boot-test" ''
    test "$#" = 1 || exit 2
    exec ${python3}/bin/python3 -I ${./phone-test.py} \
      ${verifier}/bin/verify ${smallVerifier}/bin/verify \
      ${../mobile-nixos-root-fixture/handoff.py} ${./android-v2.py} "$1"
  '';
in
test.overrideAttrs (_: {
  passthru = { inherit verifier smallVerifier; };
})

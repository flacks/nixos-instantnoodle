{
  callPackage,
  writeShellScriptBin,
  python3,
  cryptsetup,
  avbPublicKey,
}:
let
  verifier = callPackage ../mobile-boot-trust-test/verifier.nix {
    largeStage2 = true;
    phoneSizedBoot = true;
    sealedHandoff = true;
  };
in
writeShellScriptBin "mobile-signed-root-test" ''
  test "$#" = 1 || exit 2
  exec ${python3}/bin/python3 -I ${./signed-test.py} \
    ${verifier}/bin/verify ${cryptsetup}/bin/veritysetup \
    ${avbPublicKey} "$1"
''

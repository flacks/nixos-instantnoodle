{
  stdenv,
  lib,
  python3,
}:
stdenv.mkDerivation {
  pname = "oneplus8-fingerprint-app-probe-tests";
  version = "0.1";
  src = lib.fileset.toSource {
    root = ../..;
    fileset = lib.fileset.unions [
      ./probe.c
      ./test.py
      ./test-harness.c
      ../qseecom-app-lifecycle/lifecycle.h
    ];
  };
  nativeBuildInputs = [ python3 ];
  buildPhase = ''
    python3 pkgs/oneplus8-fingerprint-app-probe/test.py > verification-result
    cat verification-result
  '';
  installPhase = ''
    mkdir -p "$out"
    cp verification-result "$out/result"
  '';
}

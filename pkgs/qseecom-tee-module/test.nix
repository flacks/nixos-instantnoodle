{
  lib,
  stdenv,
  python3,
}:
stdenv.mkDerivation {
  pname = "qseecom-tee-module-tests";
  version = "0.1";
  src = lib.fileset.toSource {
    root = ../.;
    fileset = lib.fileset.unions [
      ./core.c
      ./image.c
      ./test.py
      ./test-harness.c
      ../qseecom-app-lifecycle/lifecycle.h
    ];
  };
  nativeBuildInputs = [ python3 ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 qseecom-tee-module/test.py > verification-result
    cat verification-result
    runHook postCheck
  '';
  installPhase = ''
    mkdir -p "$out"
    cp verification-result "$out/result"
  '';
}

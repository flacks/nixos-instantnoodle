{
  stdenv,
  python3,
  kernelSource,
}:
stdenv.mkDerivation {
  pname = "qseecom-app-lifecycle-tests";
  version = "0.1";
  src = ./.;
  nativeBuildInputs = [ python3 ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 test.py ${kernelSource} > verification-result
    cat verification-result
    runHook postCheck
  '';
  installPhase = ''
    mkdir -p "$out"
    cp verification-result "$out/result"
  '';
}

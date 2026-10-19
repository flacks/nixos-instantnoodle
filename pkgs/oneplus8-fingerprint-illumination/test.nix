{
  runCommand,
  python3,
  stdenv,
  patch,
  panelPatch,
}:
runCommand "oneplus8-fingerprint-illumination-tests"
  {
    nativeBuildInputs = [
      python3
      stdenv.cc
      patch
    ];
  }
  ''
    python3 ${./.}/test.py ${panelPatch}
    touch "$out"
  ''

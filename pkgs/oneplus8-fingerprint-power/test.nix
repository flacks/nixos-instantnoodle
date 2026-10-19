{
  runCommand,
  python3,
  stdenv,
}:
runCommand "oneplus8-fingerprint-power-tests"
  {
    nativeBuildInputs = [
      python3
      stdenv.cc
    ];
  }
  ''
    python3 ${./.}/test.py
    FP_BOARD_SOURCE=${../oneplus8-fingerprint-lifecycle/board.h} python3 ${./.}/test-board.py
    touch "$out"
  ''

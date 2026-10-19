{
  runCommand,
  stdenv,
  python3,
  patch,
  kernelSource,
}:
runCommand "oneplus8-venus-iova-tests"
  {
    nativeBuildInputs = [
      stdenv.cc
      python3
      patch
    ];
  }
  ''
    mkdir -p drivers/media/platform/qcom/venus
    cp ${kernelSource}/drivers/media/platform/qcom/venus/core.{c,h} drivers/media/platform/qcom/venus/
    chmod u+w drivers/media/platform/qcom/venus/*
    patch -p1 --fuzz=0 < ${./reserve-low-iova.patch}
    python3 - <<'PY'
    from pathlib import Path
    s = Path('drivers/media/platform/qcom/venus/core.c').read_text()
    start = s.index('static void venus_unreserve_iova_region(')
    end = s.index('static int venus_probe(', start)
    Path('reservation.inc').write_text(s[start:end])
    PY
    $CC -std=gnu11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
      -I. ${./test.c} -o check
    mkdir "$out"
    ./check > "$out/result.txt"
    cat "$out/result.txt"
  ''

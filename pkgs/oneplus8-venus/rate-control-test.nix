{
  runCommand,
  stdenv,
  python3,
  patch,
  kernelSource,
}:
runCommand "oneplus8-venus-rate-control-tests"
  {
    nativeBuildInputs = [
      stdenv.cc
      python3
      patch
    ];
  }
  ''
    mkdir -p drivers/media/platform/qcom/venus
    cp ${kernelSource}/drivers/media/platform/qcom/venus/venc.c \
      drivers/media/platform/qcom/venus/
    chmod u+w drivers/media/platform/qcom/venus/venc.c
    patch -p1 --fuzz=0 < ${./reject-baseline-cabac.patch}
    patch -p1 --fuzz=0 < ${./use-configured-rate.patch}
    cp ${./test-rate-control.py} test-rate-control.py
    cp ${./test-rate-control.c} test-rate-control.c
    mkdir "$out"
    python3 -B test-rate-control.py drivers/media/platform/qcom/venus build \
      > "$out/result.txt"
    cat "$out/result.txt"
  ''

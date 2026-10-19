{
  runCommand,
  stdenv,
  python3,
  patch,
  kernelSource,
}:
runCommand "oneplus8-venus-restart-tests"
  {
    nativeBuildInputs = [
      stdenv.cc
      python3
      patch
    ];
  }
  ''
    mkdir -p drivers/media/platform/qcom/venus
    for name in venc.c helpers.c core.h; do
      cp ${kernelSource}/drivers/media/platform/qcom/venus/$name \
        drivers/media/platform/qcom/venus/
    done
    chmod u+w drivers/media/platform/qcom/venus/venc.c
    patch -p1 --fuzz=0 < ${./reject-baseline-cabac.patch}
    patch -p1 --fuzz=0 < ${./use-configured-rate.patch}
    patch -p1 --fuzz=0 < ${./reset-encoder-state.patch}
    cp ${./test-restart.py} test-restart.py
    cp ${./test-restart.c} test-restart.c
    mkdir "$out"
    python3 -B test-restart.py drivers/media/platform/qcom/venus build \
      > "$out/result.txt"
    cat "$out/result.txt"
  ''

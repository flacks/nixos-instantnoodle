{
  runCommand,
  stdenv,
  python3,
  patch,
  kernelSource,
}:
runCommand "oneplus8-venus-controls-tests"
  {
    nativeBuildInputs = [
      stdenv.cc
      python3
      patch
    ];
  }
  ''
    mkdir -p drivers/media/platform/qcom/venus
    cp ${kernelSource}/drivers/media/platform/qcom/venus/{venc.c,venc_ctrls.c,core.h,helpers.c,pm_helpers.c,hfi.h,hfi_helper.h} \
      drivers/media/platform/qcom/venus/
    chmod u+w drivers/media/platform/qcom/venus/*
    patch -p1 --fuzz=0 < ${./reject-baseline-cabac.patch}
    patch -p1 --fuzz=0 < ${./h264-level-52.patch}
    patch -p1 --fuzz=0 < ${./sm8250-encoder-work-route.patch}
    cp ${./test-controls.py} test-controls.py
    cp ${./test-controls.c} test-controls.c
    mkdir "$out"
    python3 -B test-controls.py drivers/media/platform/qcom/venus build \
      > "$out/result.txt"
    python3 -B ${./test-level.py} drivers/media/platform/qcom/venus >> "$out/result.txt"
    python3 -B ${./test-work-route.py} drivers/media/platform/qcom/venus >> "$out/result.txt"
    cat "$out/result.txt"
  ''

{
  runCommand,
  stdenv,
  python3,
  patch,
  dtc,
  kernelSource,
}:
runCommand "oneplus8-venus-power-tests"
  {
    nativeBuildInputs = [
      stdenv.cc
      python3
      patch
      dtc
    ];
    PYTHONPATH = ../oneplus8-input-discovery;
  }
  ''
    mkdir -p arch/arm64/boot/dts/qcom
    cp ${kernelSource}/arch/arm64/boot/dts/qcom/sm8250.dtsi arch/arm64/boot/dts/qcom/
    chmod u+w arch/arm64/boot/dts/qcom/sm8250.dtsi
    patch -p1 --fuzz=0 < ${./sm8250-power-domains.patch}
    patch -p1 --fuzz=0 < ${./sm8250-clock-frequencies.patch}
    printf '%s\n' '/dts-v1/;' '#include "sm8250.dtsi"' > source.dts
    $CC -E -nostdinc -undef -D__DTS__ -x assembler-with-cpp \
      -Iarch/arm64/boot/dts/qcom \
      -I${kernelSource}/arch/arm64/boot/dts/qcom \
      -I${kernelSource}/scripts/dtc/include-prefixes \
      source.dts -o source.pp.dts
    dtc -q -I dts -O dtb source.pp.dts -o power.dtb
    mkdir "$out"
    python3 -B ${./power-test.py} power.dtb > "$out/result.txt"
    cat "$out/result.txt"
  ''

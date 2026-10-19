{
  lib,
  stdenv,
  python3,
  runtimeFirmware,
}:

# runtimeFirmware contains only the five owner-extracted files checked by
# embed.py. Keep these proprietary payloads outside the source repository.
stdenv.mkDerivation {
  pname = "sdx55-runtime";
  version = "2026-09-08";
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./runtime.c
      ./device.h
      ./cache.h
      ./check_common.h
      ./observe.c
      ./embed.py
    ];
  };
  nativeBuildInputs = [ python3 ];
  postUnpack = ''
    for name in firmware.bin mbn_hw.dig mbn_hw.txt mbn_sw.dig mbn_sw.txt; do
      cp ${runtimeFirmware}/"$name" "$sourceRoot/$name"
    done
  '';
  buildPhase = ''
    runHook preBuild
    python3 embed.py
    $CC -std=c11 -O2 -Wall -Wextra -Werror runtime.c -o sdx55-runtime
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    ./sdx55-runtime --self-test
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    install -Dm0555 sdx55-runtime "$out/bin/sdx55-runtime"
    runHook postInstall
  '';
  meta = {
    description = "Bounded SDX55 runtime firmware transfer with volatile MCFG cache";
    license = lib.licenses.unfree;
    platforms = lib.platforms.linux;
    mainProgram = "sdx55-runtime";
  };
}

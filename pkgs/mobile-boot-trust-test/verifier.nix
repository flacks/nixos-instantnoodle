{
  stdenv,
  android-tools,
  largeStage2 ? false,
  sealedHandoff ? false,
  phoneSizedBoot ? false,
}:

# Shared, bounded fixture verifier. Its lock state and rollback floor are
# modeled inputs; this package does not talk to firmware or secure storage.
stdenv.mkDerivation {
  pname =
    "mobile-boot-trust-verifier"
    + (if largeStage2 then "-large-stage2" else "")
    + (if phoneSizedBoot then "-phone-boot" else "")
    + (if sealedHandoff then "-sealed-handoff" else "");
  version = "1";
  src = android-tools.src;
  buildPhase = ''
    runHook preBuild
    cd vendor/avb
    $CC -std=c11 -O2 -DAVB_COMPILATION -I. -Ilibavb/crypto \
      -c libavb/*.c libavb/crypto/*.c
    $AR rcs libavb.a ./*.o
    ${if sealedHandoff then "cp ${./handoff.h} handoff.h" else ""}
    $CC -std=c11 -D_POSIX_C_SOURCE=200809L -O2 -Wall -Wextra -Werror \
      ${if largeStage2 then "-DMAX_STAGE2_IMAGE=8589934592ULL" else ""} \
      ${if phoneSizedBoot then "-DMAX_BOOT_IMAGE=100663296ULL" else ""} \
      ${if sealedHandoff then "-D_GNU_SOURCE -DENABLE_SEALED_HANDOFF" else ""} \
      -I. ${./verify.c} libavb.a -o verify
    $CC -std=c11 -O2 -Wall -Wextra -Werror ${./read-generation.c} -o read-generation
    runHook postBuild
  '';
  installPhase = ''
    mkdir -p $out/bin
    cp verify read-generation $out/bin/
  '';
}

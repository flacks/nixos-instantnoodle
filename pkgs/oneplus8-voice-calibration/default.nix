{
  kernel,
  buildPackages,
  lib,
  python3,
  requireFile,
  operationalModem ? false,
  calibrationArchiveVersion ? 1,
  calibrationData ? null,
}:

let
  name = "oneplus8-voice-calibration-v${toString calibrationArchiveVersion}.tar.xz";
  archive = if calibrationData != null then calibrationData else requireFile {
    inherit name;
    sha256 = {
      "1" = "6a55ad2215c4518acd606ebccf73cf0b12611830d0eed8901aca5acf274a0e85";
      "2" = "78bbc7b8c39e69ab466d8f8676b8cf386030d7c239470f7dad286c45fb3607e5";
    }.${toString calibrationArchiveVersion};
    message = ''
      Supply the preserved OnePlus 8 factory voice calibration header archive:
        nix-store --add-fixed sha256 ${name}
      See pkgs/oneplus8-voice-calibration/README.md. This input is private;
      downloading or substituting calibration from another model is unsupported.
    '';
  };
  mailboxTests = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./mailbox-test.py
      ./mailbox-test.c
    ];
  };
in
assert kernel.system == "aarch64-linux";
assert !operationalModem || (kernel.features.operationalModemRecovery or false);
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
kernel.overrideAttrs (old: {
  pname = "oneplus8-voice-modules";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    python3
    buildPackages.stdenv.cc
  ];
  postConfigure = (old.postConfigure or "") + ''
    cmp "$buildRoot/.config" ${kernel}/build.config
    test -s ${kernel}/Module.symvers
    grep -qx 'CONFIG_SND_SOC_QDSP6_Q6VOICE=m' "$buildRoot/.config"
    grep -qx '# CONFIG_MODVERSIONS is not set' "$buildRoot/.config"
    grep -qx '# CONFIG_TRIM_UNUSED_KSYMS is not set' "$buildRoot/.config"
  '';
  preBuild = "";
  buildFlags = [ "modules_prepare" ];
  postBuild = ''
    cp ${kernel}/Module.symvers Module.symvers
    mkdir voice-modules factory-data
    tar -xJf ${archive} -C factory-data
    for name in stream device processor; do
      cp "factory-data/oneplus8-voice-$name-data.h" "voice-modules/$name-data.h"
    done
    cp ${./provider.c} voice-modules/provider.c
    cp ${./mailbox.c} voice-modules/mailbox.c
    cp ${./topology-rx.c} voice-modules/topology-rx.c
    cp ${./topology-tx.c} voice-modules/topology-tx.c
    cp ${./mfc.h} voice-modules/mfc.h
    cp ${./volume.h} voice-modules/volume.h
    cp ../sound/soc/qcom/qdsp6/*.h voice-modules/
    cp ${./Makefile} voice-modules/Makefile
    HOST_CC=${buildPackages.stdenv.cc}/bin/cc \
      python3 -B ${mailboxTests}/mailbox-test.py --source voice-modules/mailbox.c
    ${lib.optionalString operationalModem ''
      HOST_CC=${buildPackages.stdenv.cc}/bin/cc \
        python3 -B ${mailboxTests}/mailbox-test.py --source voice-modules/mailbox.c \
          --operational --kernel-source "$PWD/.."
    ''}
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS="-Werror${lib.optionalString operationalModem " -DONEPLUS8_OPERATIONAL_MODEM"}" \
      M="$PWD/voice-modules" modules
    python3 -B ${./lifetime-test.py} --source voice-modules/provider.c --data factory-data
    python3 -B ${./volume-test.py} --source voice-modules/provider.c --header voice-modules/volume.h
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-voice"
    cp voice-modules/*.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp voice-modules/Module.symvers .config "$out/share/oneplus8-voice/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-voice/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Qualified OnePlus 8 voice mailbox, DSP topology and calibration helpers";
    # Source is GPL; the embedded factory table input is not redistributed.
    license = [
      lib.licenses.gpl2Only
      lib.licenses.unfree
    ];
  };
})

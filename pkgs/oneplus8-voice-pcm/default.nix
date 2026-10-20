{
  kernel,
  lib,
  python3,
  ownerFixture,
}:

assert kernel.system == "aarch64-linux";
assert lib.any (flag: lib.hasInfix "ccache-links-wrapper" flag) kernel.makeFlags;
let
  # Callers may supply a string beneath a whole upstream flake source. Only the
  # owner test itself is a build input; unrelated upstream tools must not rebuild
  # the runtime module and its generated qualification manifest.
  ownerFixtureFile = builtins.path {
    path = ownerFixture;
    name = "q6voice-pcm-owner-fixture.py";
  };
in
kernel.overrideAttrs (old: {
  pname = "oneplus8-voice-pcm";
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ python3 ];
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
    mkdir voice-pcm
    cp ${./load.py} voice-pcm/load.py
    cp ${./load-test.py} voice-pcm/load-test.py
    python3 -B voice-pcm/load-test.py
    cp ${./alsa.c} voice-pcm/alsa.c
    cp ${./topology.c} voice-pcm/topology.c
    cp ${./Makefile} voice-pcm/Makefile
    cp ../sound/soc/qcom/qdsp6/q6voice{,-pcm}.h voice-pcm/
    cp ../sound/soc/qcom/qdsp6/q6core.h voice-pcm/
    make $makeFlags "''${makeFlagsArray[@]}" -j"$NIX_BUILD_CORES" \
      KCFLAGS=-Werror M="$PWD/voice-pcm" modules
    python3 -B ${./alsa-test.py} --source voice-pcm/alsa.c \
      --headers voice-pcm --work-dir "$buildRoot"
    python3 -B ${./integration-test.py} --source "$buildRoot/.." \
      --endpoint voice-pcm/alsa.c --owner-fixture ${ownerFixtureFile} \
      --alsa-fixture ${./alsa-test.py} --work-dir "$buildRoot"
    cmp "$buildRoot/.config" ${kernel}/build.config
  '';
  preInstall = "";
  postInstall = "";
  installPhase = ''
    mkdir -p "$out/lib/modules/${kernel.modDirVersion}/extra" "$out/share/oneplus8-voice-pcm"
    cp voice-pcm/*.ko "$out/lib/modules/${kernel.modDirVersion}/extra/"
    cp voice-pcm/Module.symvers .config "$out/share/oneplus8-voice-pcm/"
    printf '%s\n' '${kernel}' > "$out/share/oneplus8-voice-pcm/baseline-kernel"
  '';
  dontPatchELF = true;
  meta = (old.meta or { }) // {
    description = "Experimental OnePlus 8 modem call PCM endpoint";
    license = lib.licenses.gpl2Only;
  };
})

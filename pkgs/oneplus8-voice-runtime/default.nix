{
  lib,
  stdenvNoCC,
  makeWrapper,
  python3,
  callPackage,
  alsa-utils,
  kmod,
  systemd,
  hostPCM ? false,
}:

let
  transport = callPackage ../oneplus8-voice-transport-diagnostic { };
  q6voiced = callPackage ../q6voiced { };
in
stdenvNoCC.mkDerivation {
  pname = "oneplus8-voice-runtime";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    makeWrapper
    python3
  ];
  dontBuild = true;
  doCheck = true;
  doInstallCheck = true;
  passthru.features.generationBoundQualification = true;
  passthru.features.retiredRouteProof = true;
  checkPhase = ''
    python3 -B runtime-test.py
    python3 -B prepare-test.py
    python3 -B generation-test.py
  '';
  postPatch = ''
    cp ${../oneplus8-voice-transport-diagnostic/audio_owner.py} audio_owner.py
    cp ${../embedded-sdx55-boot/kernel_control.py} kernel_control.py
    cp ${../../system/mobile/oneplus8/audio/VoiceCall.conf} VoiceCall.conf
    substituteInPlace runtime.py \
      --replace-fail '@transport@' '${transport}' \
      --replace-fail '@q6voiced@' '${q6voiced}' \
      --replace-fail '@host_pcm@' '${lib.boolToString hostPCM}'
  '';
  installPhase = ''
    mkdir -p "$out/bin" "$out/share/oneplus8-voice-runtime"
    install -m 0444 runtime.py "$out/share/oneplus8-voice-runtime/"
    install -m 0444 prepare.py "$out/share/oneplus8-voice-runtime/"
    install -m 0444 generation.py kernel_control.py audio_owner.py "$out/share/oneplus8-voice-runtime/"
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-voice-runtime" \
      --add-flags "-B $out/share/oneplus8-voice-runtime/runtime.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          alsa-utils
          kmod
          systemd
        ]
      }
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-voice-prepare" \
      --add-flags "-B $out/share/oneplus8-voice-runtime/prepare.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          kmod
          systemd
        ]
      }
  '';
  installCheckPhase = ''
    python3 -I -B ${./verify-install.py} "$out"
  '';
  meta = {
    description = "Continuous OnePlus 8 call audio on a qualified kernel boot";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

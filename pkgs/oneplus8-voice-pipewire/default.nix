{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  pipewire,
  coreutils,
  modemmanager,
  alsa-utils,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-voice-pipewire";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    python3
    makeWrapper
  ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    python3 -B bridge-test.py
    python3 -B routing-test.py
  '';
  installPhase = ''
    install -Dm0444 bridge.py "$out/share/oneplus8-voice-pipewire/bridge.py"
    install -Dm0444 routing.py "$out/share/oneplus8-voice-pipewire/routing.py"
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-voice-pipewire" \
      --add-flags "-B $out/share/oneplus8-voice-pipewire/bridge.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          pipewire
          coreutils
          modemmanager
          alsa-utils
        ]
      }
  '';
  meta = {
    description = "Bounded paired modem PCM and PipeWire qualification";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

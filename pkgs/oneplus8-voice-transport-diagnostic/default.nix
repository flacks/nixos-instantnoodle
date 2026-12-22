{
  lib,
  makeWrapper,
  python3,
  qrtr,
  stdenvNoCC,
}:

stdenvNoCC.mkDerivation {
  pname = "oneplus8-voice-transport-diagnostic";
  version = "0.1.0";
  src = lib.cleanSource ./.;

  nativeBuildInputs = [
    makeWrapper
    python3
  ];
  dontBuild = true;

  postPatch = ''
    substituteInPlace oneplus8-voice-pdr-probe.py \
      --replace-fail '@libqrtr@' '${lib.getLib qrtr}/lib/libqrtr.so.1'
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    python3 -B oneplus8-voice-apr-relay-test.py
    python3 -B notifier-test.py
    python3 -B lifetime-test.py
    python3 -B qualification-test.py
    python3 -B ssctl-test.py
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    destination="$out/share/oneplus8-voice-transport-diagnostic"
    mkdir -p "$destination" "$out/bin"
    for script in oneplus8-voice-apr-relay oneplus8-voice-pdr-direct-relay oneplus8-voice-pdr-probe; do
      install -m 0444 "$script.py" "$destination/"
      makeWrapper ${python3}/bin/python3 "$out/bin/$script" \
        --add-flags "-B $destination/$script.py" \
        --prefix PATH : ${lib.makeBinPath [ qrtr ]}
    done
    install -m 0444 lifetime.py audio_owner.py "$destination/"
    install -m 0444 oneplus8-modem-ssctl.py "$destination/"
    install -m 0444 README.md "$destination/"
    runHook postInstall
  '';

  meta = {
    description = "Bounded SDX55 to ADSP voice transport diagnostics for OnePlus 8";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

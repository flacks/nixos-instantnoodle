{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  alsa-lib,
  alsa-utils,
  pipewire,
  coreutils,
  modemmanager,
  systemd,
  bridgePackage,
  runtimePackage,
}:
stdenvNoCC.mkDerivation {
  pname = "oneplus8-voice-route";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    python3
    makeWrapper
  ];
  dontBuild = true;
  doCheck = true;
  doInstallCheck = true;
  passthru.features.generationBoundRuntimeOwner = true;
  passthru.features.retiredRouteAdmission = runtimePackage.features.retiredRouteProof or false;
  checkPhase = ''
    ONEPLUS8_TEST_RUNTIME=${runtimePackage}/share/oneplus8-voice-runtime \
      python3 -B -m unittest discover -p 'test_*.py'
  '';
  postPatch = ''
    substituteInPlace main.py \
      --replace-fail '@bridge@' '${bridgePackage}' \
      --replace-fail '@runtime@' '${runtimePackage}' \
      --replace-fail '@alsa@' '${alsa-lib}'
  '';
  installPhase = ''
    mkdir -p "$out/share/oneplus8-voice-route"
    install -m 0444 main.py hardware.py session.py server.py "$out/share/oneplus8-voice-route/"
    makeWrapper ${python3}/bin/python3 "$out/bin/oneplus8-voice-route" \
      --add-flags "-B $out/share/oneplus8-voice-route/main.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          alsa-utils
          pipewire
          coreutils
          modemmanager
          systemd
        ]
      }
  '';
  installCheckPhase = ''
    python3 -I -B ${./verify-install.py} "$out" ${runtimePackage} ${bridgePackage}
  '';
  meta = {
    description = "Supervised, call-bound OnePlus 8 audio route executor";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

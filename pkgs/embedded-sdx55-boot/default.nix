{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  systemd,
  networkmanager,
  libqmi,
  qrtr,
  callPackage,
  path,
  loader,
  kernel,
  voiceGenerationSource ? ../oneplus8-voice-runtime/generation.py,
  imsaStatus ? callPackage ./imsa-status.nix {
    inherit libqmi;
    qrtr = callPackage "${path}/pkgs/by-name/qr/qrtr/package.nix" { };
  },
}:
stdenvNoCC.mkDerivation {
  pname = "embedded-sdx55-boot";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    python3
    makeWrapper
  ];
  dontBuild = true;
  doCheck = true;
  doInstallCheck = true;
  postPatch = ''
    cp ${voiceGenerationSource} voice_generation.py
    substituteInPlace boot.py \
      --replace-fail '@loader@' '${loader}' \
      --replace-fail '@kernel@' '${kernel}'
    substituteInPlace readiness.py --replace-fail '@imsaStatus@' '${imsaStatus}'
  '';
  checkPhase = ''
    python3 -B -m unittest discover -p 'test_*.py'
  '';
  installPhase = ''
    install -Dm0444 boot.py "$out/share/embedded-sdx55-boot/boot.py"
    install -m0444 kernel_control.py firmware.py provider.py recovery.py services.py \
      coordinator.py discovery.py readiness.py voice_generation.py "$out/share/embedded-sdx55-boot/"
    makeWrapper ${python3}/bin/python3 "$out/bin/embedded-sdx55-boot" \
      --add-flags "-I -B $out/share/embedded-sdx55-boot/boot.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          systemd
          networkmanager
          libqmi
          qrtr
        ]
      }
  '';
  installCheckPhase = ''
    python3 -I -B ${./verify-install.py} "$out/bin/embedded-sdx55-boot"
  '';
  passthru.features = {
    generationBoundTransfer = true;
    generationBoundProvider = true;
    generationBoundKernelActions = true;
    generationBoundServiceActions = true;
    generationBoundServiceGates = true;
    operationalCoordinator = true;
  };
  meta = {
    description = "Manifest-bound embedded SDX55 boot and bounded modem recovery";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  systemd,
  networkmanager,
  loader,
  kernel,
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
    substituteInPlace boot.py \
      --replace-fail '@loader@' '${loader}' \
      --replace-fail '@kernel@' '${kernel}'
  '';
  checkPhase = ''
    python3 -B -m unittest discover -p 'test_*.py'
  '';
  installPhase = ''
    install -Dm0444 boot.py "$out/share/embedded-sdx55-boot/boot.py"
    install -m0444 kernel_control.py firmware.py provider.py recovery.py services.py "$out/share/embedded-sdx55-boot/"
    makeWrapper ${python3}/bin/python3 "$out/bin/embedded-sdx55-boot" \
      --add-flags "-I -B $out/share/embedded-sdx55-boot/boot.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          systemd
          networkmanager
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
  };
  meta = {
    description = "Manifest-bound embedded SDX55 boot and bounded modem recovery";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

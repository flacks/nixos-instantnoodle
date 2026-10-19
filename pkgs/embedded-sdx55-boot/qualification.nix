{
  lib,
  stdenvNoCC,
  python3,
  makeWrapper,
  systemd,
  networkmanager,
  supervisor,
}:
stdenvNoCC.mkDerivation {
  pname = "embedded-sdx55-boot-qualification";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    python3
    makeWrapper
  ];
  dontBuild = true;
  postPatch = ''
    substituteInPlace qualification.py --replace-fail '@supervisor@' '${supervisor}'
    cp ${supervisor}/share/embedded-sdx55-boot/boot.py boot.py
  '';
  doCheck = true;
  checkPhase = ''
    python3 -B -m unittest test_qualification
  '';
  installPhase = ''
    install -Dm0444 qualification.py "$out/share/embedded-sdx55-boot/qualification.py"
    makeWrapper ${python3}/bin/python3 "$out/bin/embedded-sdx55-boot-qualification" \
      --add-flags "-I -B $out/share/embedded-sdx55-boot/qualification.py" \
      --prefix PATH : ${
        lib.makeBinPath [
          systemd
          networkmanager
        ]
      }
  '';
  meta = {
    description = "Controlled held-startup qualification of embedded SDX55 boot recovery";
    license = lib.licenses.mit;
    platforms = [ "aarch64-linux" ];
  };
}

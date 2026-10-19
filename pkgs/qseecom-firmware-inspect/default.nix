{
  lib,
  stdenvNoCC,
  python3,
}:

stdenvNoCC.mkDerivation {
  pname = "qseecom-firmware-inspect";
  version = "0.1";
  src = ./.;
  nativeBuildInputs = [ python3 ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    PYTHONDONTWRITEBYTECODE=1 python3 -m unittest -v
  '';
  installPhase = ''
    mkdir -p "$out/bin" "$out/share/doc/qseecom-firmware-inspect"
    install -m755 firmware.py "$out/bin/qseecom-firmware-inspect"
    install -m644 README.md "$out/share/doc/qseecom-firmware-inspect/"
    patchShebangs "$out/bin"
  '';
  meta = {
    description = "Offline inspector for the split QSEECom ELF64 firmware profile";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
    mainProgram = "qseecom-firmware-inspect";
  };
}

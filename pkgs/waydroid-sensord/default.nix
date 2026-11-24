{
  lib,
  stdenv,
  python3,
}:

let
  python = python3.withPackages (p: [ p.dbus-next ]);
in
stdenv.mkDerivation {
  pname = "waydroid-sensord";
  version = "0.1.0";
  src = lib.cleanSource ../../system/mobile;
  dontConfigure = true;
  dontBuild = true;
  nativeBuildInputs = [ python ];
  doCheck = true;
  checkPhase = ''
    python3 -B $src/tests/waydroid-sensord.py
  '';
  installPhase = ''
    install -Dm755 sensors/waydroid-sensord "$out/bin/waydroid-sensord"
    patchShebangs "$out/bin"
  '';
  meta = {
    description = "Host compass for the Waydroid sensor HAL";
    license = lib.licenses.mit;
  };
}

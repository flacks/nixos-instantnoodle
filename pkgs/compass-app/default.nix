{
  lib,
  stdenv,
  pkg-config,
  gtk4,
}:

stdenv.mkDerivation {
  pname = "compass-app";
  version = "0.1.0";
  src = ./.;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [ gtk4 ];
  buildPhase = ''
    runHook preBuild
    $CC -O2 -Wall -Wextra -Werror $(pkg-config --cflags gtk4) \
      compass.c -o compass $(pkg-config --libs gtk4) -lm
    runHook postBuild
  '';
  installPhase = ''
    install -Dm755 compass "$out/bin/compass"
    install -Dm644 ${./compass.desktop} "$out/share/applications/org.mobilelinux.Compass.desktop"
    install -Dm644 ${./compass.svg} "$out/share/icons/hicolor/scalable/apps/compass.svg"
  '';
  meta = {
    description = "Compass rose for testing the OnePlus 8 host compass";
    license = lib.licenses.mit;
  };
}

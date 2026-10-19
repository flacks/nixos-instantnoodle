{
  lib,
  pkg-config,
  stdenv,
  wayland,
  wayland-scanner,
  wlr-protocols,
}:

stdenv.mkDerivation {
  pname = "waydroid-window-visibility";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [
    pkg-config
    wayland-scanner
  ];
  buildInputs = [ wayland ];
  buildPhase = ''
    runHook preBuild
    protocol=${wlr-protocols}/share/wlr-protocols/unstable/wlr-foreign-toplevel-management-unstable-v1.xml
    wayland-scanner client-header "$protocol" foreign-toplevel-client-protocol.h
    wayland-scanner private-code "$protocol" foreign-toplevel-protocol.c
    $CC -std=c11 -Wall -Wextra -Werror \
      $(pkg-config --cflags wayland-client) visibility.c foreign-toplevel-protocol.c \
      $(pkg-config --libs wayland-client) -o waydroid-window-visibility
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    $CC -std=c11 -Wall -Wextra -Werror \
      $(pkg-config --cflags wayland-client) test-visibility.c foreign-toplevel-protocol.c \
      $(pkg-config --libs wayland-client) -o test-visibility
    ./test-visibility
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    install -D -m 0755 waydroid-window-visibility "$out/bin/waydroid-window-visibility"
    runHook postInstall
  '';
  meta = {
    description = "Event-driven Wayland visibility observer for the shared Android window";
    license = lib.licenses.mit;
    platforms = lib.platforms.linux;
  };
}

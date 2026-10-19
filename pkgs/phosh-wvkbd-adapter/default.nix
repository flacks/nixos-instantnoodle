{
  dbus,
  lib,
  makeWrapper,
  pkg-config,
  python3,
  stdenv,
  wayland,
  wayland-scanner,
}:

let
  python = python3.withPackages (ps: [ ps.dbus-next ]);
in
stdenv.mkDerivation {
  pname = "phosh-wvkbd-adapter";
  version = "0.3.0";

  src = lib.cleanSource ./.;

  nativeBuildInputs = [
    makeWrapper
    pkg-config
    wayland-scanner
  ];
  buildInputs = [ wayland ];
  nativeCheckInputs = [
    dbus
    python
  ];

  doCheck = true;

  buildPhase = ''
    runHook preBuild
    wayland-scanner client-header \
      input-method-unstable-v2.xml \
      input-method-client-protocol.h
    wayland-scanner private-code \
      input-method-unstable-v2.xml \
      input-method-protocol.c
    $CC -std=c11 -Wall -Wextra -Werror \
      $(pkg-config --cflags wayland-client) \
      input_method_monitor.c input-method-protocol.c \
      $(pkg-config --libs wayland-client) \
      -o phosh-wvkbd-input-method-monitor
    runHook postBuild
  '';

  checkPhase = ''
    runHook preCheck
    $CC -std=c11 -Wall -Wextra -Werror -I. \
      $(pkg-config --cflags wayland-client) \
      tests/test_input_method_monitor.c input-method-protocol.c \
      $(pkg-config --libs wayland-client) -o test-input-method-monitor
    ./test-input-method-monitor
    dbus-run-session \
      --config-file=${dbus}/share/dbus-1/session.conf \
      -- ${python}/bin/python -m unittest discover -s tests -v
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    install -D -m 0644 phosh_wvkbd_adapter.py "$out/libexec/phosh-wvkbd-adapter.py"
    install -D -m 0755 phosh-wvkbd-input-method-monitor \
      "$out/libexec/phosh-wvkbd-input-method-monitor"
    makeWrapper ${python}/bin/python "$out/bin/phosh-wvkbd-adapter" \
      --add-flags "$out/libexec/phosh-wvkbd-adapter.py"
    runHook postInstall
  '';

  meta = {
    description = "Phosh OSK D-Bus adapter for wvkbd";
    license = lib.licenses.mit;
    mainProgram = "phosh-wvkbd-adapter";
    platforms = lib.platforms.linux;
  };
}

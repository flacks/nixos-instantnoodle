{ stdenv, python3 }:
stdenv.mkDerivation {
  pname = "waydroid-camera-demand";
  version = "0.1.0";
  src = ./.;
  nativeBuildInputs = [ python3 ];
  dontConfigure = true;
  buildPhase = ''
    $CC -Wall -Wextra -Werror -O2 client-events.c -o camera-client-events
  '';
  doCheck = true;
  checkPhase = ''
    python3 test-demand.py
    python3 test-config.py
    python3 test-overlay.py
  '';
  installPhase = ''
    install -Dm755 camera-client-events "$out/bin/camera-client-events"
    install -Dm644 demand.py "$out/libexec/demand.py"
  '';
}

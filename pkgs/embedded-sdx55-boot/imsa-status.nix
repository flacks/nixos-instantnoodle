{
  lib,
  stdenv,
  pkg-config,
  libqmi,
  qrtr,
}:
stdenv.mkDerivation {
  pname = "oneplus8-imsa-bound-status";
  version = "0.1.0";
  dontUnpack = true;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    libqmi
    qrtr
  ];
  buildPhase = ''
    $CC -Wall -Wextra -Werror -Wno-unused-parameter ${./imsa-status.c} \
      $(pkg-config --cflags --libs qmi-glib qrtr-glib) -o oneplus8-imsa-bound-status
  '';
  installPhase = ''
    install -Dm0755 oneplus8-imsa-bound-status "$out/bin/oneplus8-imsa-bound-status"
  '';
  doInstallCheck = true;
  installCheckPhase = ''
    set +e
    "$out/bin/oneplus8-imsa-bound-status" >usage.log 2>&1
    result=$?
    set -e
    test "$result" -eq 2
    grep -q '^Usage: oneplus8-imsa-bound-status BINDING (0..2)$' usage.log
  '';
  meta = {
    description = "Client-local bound IMS registration and service status reader";
    license = lib.licenses.gpl2Plus;
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-imsa-bound-status";
  };
}

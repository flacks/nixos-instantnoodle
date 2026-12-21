{
  lib,
  stdenv,
  pkg-config,
  libqmi,
  libqrtr-glib,
}:
stdenv.mkDerivation {
  pname = "oneplus8-ringback-status";
  version = "0.1.0";
  src = lib.cleanSource ./.;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    libqmi
    libqrtr-glib
  ];
  buildPhase = ''
    runHook preBuild
    $CC -Wall -Wextra -Werror observer.c $(pkg-config --cflags --libs qmi-glib qrtr-glib) -o observer
    runHook postBuild
  '';
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    $CC -Wall -Wextra -Werror test.c $(pkg-config --cflags --libs qmi-glib) -o fixtures
    ./fixtures
    for arg in 29 121 invalid; do
      rc=0
      ./observer "$arg" >usage.log 2>&1 || rc=$?
      test "$rc" = 2
      grep -q '^Usage: oneplus8-ringback-status ' usage.log
    done
    runHook postCheck
  '';
  installPhase = ''
    runHook preInstall
    install -Dm0755 observer "$out/bin/oneplus8-ringback-status"
    runHook postInstall
  '';
  meta = {
    description = "Bounded outgoing ringback status reader for the OnePlus 8";
    license = lib.licenses.gpl2Plus;
    platforms = lib.platforms.linux;
    mainProgram = "oneplus8-ringback-status";
  };
}

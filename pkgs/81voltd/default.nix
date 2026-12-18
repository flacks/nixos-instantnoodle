{
  lib,
  stdenv,
  fetchFromGitLab,
  meson,
  ninja,
  pkg-config,
  glib,
  modemmanager,
  libqmi,
  qrtr,
  dbus,
  python3,
}:

stdenv.mkDerivation {
  pname = "81voltd";
  version = "1.2.0";

  src = fetchFromGitLab {
    domain = "gitlab.postmarketos.org";
    owner = "modem";
    repo = "81voltd";
    rev = "a7794dd6c8ac216a97dc5a931edab2dfc46eca2a";
    hash = "sha256-eV5KmvPKNmaCNe0e3Wk9Yq7URDumIAX1KB5WuxqRzWw=";
  };

  patches = [
    ./qrtr-node-discovery.patch
    ./owned-bearer-lifecycle.patch
    ./modem-readiness.patch
    ./owned-bearer-absence.patch
    ./cached-address-replay.patch
    ./publish-after-registration.patch
  ];
  doCheck = true;
  nativeCheckInputs = [
    dbus
    (python3.withPackages (p: [ p.dbus-next ]))
  ];
  postCheck = ''
    $CC -Wall -Wextra -Wno-unused-parameter -I.. \
      ${./lifecycle-test.c} ../qvd-modem.c ../qvd-connection.c \
      $(pkg-config --cflags --libs mm-glib gio-unix-2.0) -o lifecycle-test
    python3 -B ${./lifecycle-test.py} ./lifecycle-test
  '';
  nativeBuildInputs = [
    meson
    ninja
    pkg-config
  ];
  buildInputs = [
    glib
    modemmanager
    libqmi
    qrtr
  ];

  meta = {
    description = "Qualcomm IMS data service for ModemManager and QRTR";
    homepage = "https://gitlab.postmarketos.org/modem/81voltd";
    license = lib.licenses.gpl2Plus;
    platforms = qrtr.meta.platforms;
    mainProgram = "81voltd";
  };
}

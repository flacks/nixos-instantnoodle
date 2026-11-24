{
  lib,
  stdenv,
  fetchFromGitLab,
  intltool,
  meson,
  mesonEmulatorHook,
  ninja,
  pkg-config,
  gtk-doc,
  docbook-xsl-nons,
  docbook_xml_dtd_412,
  glib,
  json-glib,
  libsoup_3,
  libnotify,
  gdk-pixbuf,
  modemmanager,
  avahi,
  glib-networking,
  python3,
  wrapGAppsHook3,
  gobject-introspection,
  vala,
  withDemoAgent ? false,
}:

# GeoClue 2.8.2 from the nixpkgs expression, with the compass source enabled.
# It reads net.hadess.SensorProxy.Compass and supplies Location.heading to
# clients such as GNOME Maps. The phone's nixpkgs pins GeoClue 2.7.2, which has
# no compass source, so this is a standalone package rather than an override.
stdenv.mkDerivation (finalAttrs: {
  pname = "geoclue";
  version = "2.8.2";

  outputs = [
    "out"
    "dev"
    "devdoc"
  ];

  src = fetchFromGitLab {
    domain = "gitlab.freedesktop.org";
    owner = "geoclue";
    repo = "geoclue";
    tag = finalAttrs.version;
    hash = "sha256-fjF0yd3+b+q3gTW2PpPNFE6zQafilj/g9rXWSgs/XGE=";
  };

  patches = [
    ./nixpkgs/add-option-for-installation-sysconfdir.patch
    ./nixpkgs/fix-sysusers_dir.patch
    ./native-consent.patch
    ./consent-timeout.patch
  ];

  separateDebugInfo = true;

  nativeBuildInputs = [
    pkg-config
    intltool
    meson
    ninja
    wrapGAppsHook3
    python3
    vala
    gobject-introspection
    # devdoc
    gtk-doc
    docbook-xsl-nons
    docbook_xml_dtd_412
  ]
  ++ lib.optionals (!stdenv.buildPlatform.canExecute stdenv.hostPlatform) [
    mesonEmulatorHook
  ];

  buildInputs = [
    glib
    json-glib
    libsoup_3
    avahi
  ]
  ++ lib.optionals withDemoAgent [
    libnotify
    gdk-pixbuf
  ]
  ++ lib.optionals (!stdenv.hostPlatform.isDarwin) [
    modemmanager
  ];

  propagatedBuildInputs = [
    glib
    glib-networking
  ];

  mesonFlags = [
    "-Dsystemd-system-unit-dir=${placeholder "out"}/lib/systemd/system"
    "-Ddemo-agent=${lib.boolToString withDemoAgent}"
    "--sysconfdir=/etc"
    "-Dsysconfdir_install=${placeholder "out"}/etc"
    "-Ddbus-srv-user=geoclue"
    "-Dcompass=true"
  ];

  postPatch = ''
    chmod +x demo/install-file.py
    patchShebangs demo/install-file.py
  '';

  postCheck = ''
    ${python3}/bin/python ${../../system/mobile/tests/geoclue-native-consent.py} "$NIX_BUILD_TOP/$sourceRoot"
    ${python3}/bin/python ${../../system/mobile/tests/geoclue-client-start.py} "$NIX_BUILD_TOP/$sourceRoot"
  '';
  doCheck = true;

  meta = {
    description = "Geolocation framework and some data providers, with the compass source";
    homepage = "https://gitlab.freedesktop.org/geoclue/geoclue";
    license = lib.licenses.lgpl21Plus;
    platforms = lib.platforms.linux;
  };
})

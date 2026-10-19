{
  lib,
  stdenvNoCC,
  python3,
  glib,
  wrapGAppsHook3,
  gobject-introspection,
}:

let
  python = python3.withPackages (ps: [ ps.pygobject3 ]);
in
stdenvNoCC.mkDerivation {
  pname = "oneplus8-touch-wake";
  version = "0.1";
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./daemon.py
      ./policy.py
      ./test-policy.py
      ./test-daemon.py
      ./mobi.phosh.touch-wake.gschema.xml
    ];
  };
  nativeBuildInputs = [
    wrapGAppsHook3
    gobject-introspection
  ];
  buildInputs = [ glib ];
  doCheck = true;
  checkPhase = ''
    ${python}/bin/python3 -B test-policy.py
    ${python}/bin/python3 -B test-daemon.py
    ${python}/bin/python3 -B -c 'from gi.repository import Gio, GLib'
    glib-compile-schemas --strict --dry-run .
  '';
  installPhase = ''
    mkdir -p "$out/bin" "$out/libexec/oneplus8-touch-wake" "$out/share/glib-2.0/schemas"
    cp daemon.py policy.py "$out/libexec/oneplus8-touch-wake/"
    cp mobi.phosh.touch-wake.gschema.xml "$out/share/glib-2.0/schemas/"
    glib-compile-schemas "$out/share/glib-2.0/schemas"
    makeWrapper ${python}/bin/python3 "$out/bin/oneplus8-touch-wake" \
      --add-flags "-B $out/libexec/oneplus8-touch-wake/daemon.py"
  '';
  meta = {
    description = "Proximity-gated low-power touch wake for Phosh";
    license = lib.licenses.gpl3Plus;
    platforms = lib.platforms.linux;
  };
}

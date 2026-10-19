{
  gdm,
  glib,
  stdenvNoCC,
}:

# GNOME Settings also uses this schema in sessions managed without GDM.
stdenvNoCC.mkDerivation {
  pname = "gdm-settings-schemas";
  inherit (gdm) version src;

  nativeBuildInputs = [ glib ];
  dontConfigure = true;
  dontBuild = true;

  installPhase = ''
    runHook preInstall
    install -Dm644 data/org.gnome.login-screen.gschema.xml \
      "$out/share/glib-2.0/schemas/org.gnome.login-screen.gschema.xml"
    glib-compile-schemas --strict "$out/share/glib-2.0/schemas"
    runHook postInstall
  '';

  meta = {
    description = "GDM settings schema for desktop authentication preferences";
    inherit (gdm.meta) homepage license platforms;
  };
}

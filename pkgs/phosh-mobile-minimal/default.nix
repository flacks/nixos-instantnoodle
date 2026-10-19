{
  lib,
  fetchurl,
  phosh,
  gnome-shell-schemas,
  gnome-control-center-schemas,
}:

(phosh.override {
  gnome-shell = gnome-shell-schemas;
  gnome-control-center = gnome-control-center-schemas;
}).overrideAttrs
  (old: {
    version = "0.58.0";
    src = fetchurl {
      url = "https://sources.phosh.mobi/releases/phosh/phosh-0.58.0.tar.xz";
      hash = "sha256-uTavNOvtFbKdT5QcSKoyikfanC5Ry/bviQQKkPUi7XM=";
    };
    # The optional PDF-ticket lockscreen plugin is the sole Evince user. Preserve
    # the other lockscreen and quick-setting plugins, including emergency info.
    buildInputs = builtins.filter (package: lib.getName package != "evince") old.buildInputs;
    # The release archive bundles these subprojects at the same revisions as
    # Nixpkgs. Keep Nixpkgs' separately pinned sources and their patch hooks.
    postPatch = ''
      rm -rf subprojects/gvc subprojects/libcall-ui
    ''
    + (old.postPatch or "")
    + ''
      substituteInPlace plugins/meson.build --replace-fail "  'ticket-box'," ""
    '';
  })

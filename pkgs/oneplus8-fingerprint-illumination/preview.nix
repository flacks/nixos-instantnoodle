{
  stdenv,
  pkg-config,
  gtk3,
  gtk-layer-shell,
  wrapGAppsHook3,
}:
stdenv.mkDerivation {
  pname = "oneplus8-fingerprint-preview";
  version = "0.1.0";
  dontUnpack = true;
  nativeBuildInputs = [
    pkg-config
    wrapGAppsHook3
  ];
  buildInputs = [
    gtk3
    gtk-layer-shell
  ];
  buildPhase = ''
    $CC -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter \
      ${./preview.c} -o oneplus8-fingerprint-preview \
      $(pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0)
  '';
  installPhase = ''
    mkdir -p "$out/bin"
    cp oneplus8-fingerprint-preview "$out/bin/"
  '';
  meta.description = "Bounded unprivileged optical fingerprint illumination preview";
}

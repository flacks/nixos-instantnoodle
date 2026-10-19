{
  stdenv,
  lib,
  pkg-config,
  makeWrapper,
  gst_all_1,
}:
stdenv.mkDerivation {
  pname = "oneplus8-venus-encoder-smoke";
  version = "0.1";
  dontUnpack = true;
  nativeBuildInputs = [
    pkg-config
    makeWrapper
  ];
  buildInputs = [
    gst_all_1.gstreamer
    gst_all_1.gst-plugins-base
  ];
  buildPhase = ''
    $CC -std=gnu11 -O2 -Wall -Wextra -Werror ${./encoder-smoke.c} \
      $(pkg-config --cflags --libs gstreamer-app-1.0) -o encoder-smoke
  '';
  installPhase = ''
    install -Dm755 encoder-smoke "$out/bin/encoder-smoke"
    wrapProgram "$out/bin/encoder-smoke" \
      --set GST_PLUGIN_PATH_1_0 "" \
      --set GST_PLUGIN_SYSTEM_PATH_1_0 ${
        lib.makeSearchPath "lib/gstreamer-1.0" [
          (lib.getLib gst_all_1.gstreamer)
          gst_all_1.gst-plugins-base
          gst_all_1.gst-plugins-good
          gst_all_1.gst-plugins-bad
        ]
      }
  '';
  meta = {
    description = "Bounded synthetic H.264 encode and software decode check";
    license = lib.licenses.gpl2Only;
  };
}

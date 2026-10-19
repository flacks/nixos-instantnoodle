# Development-only plugin: callers must also use the GL synchronization patch.
{
  lib,
  stdenv,
  pkg-config,
  gst_all_1,
  libgbm,
  libdrm,
}:
stdenv.mkDerivation {
  pname = "aperture-linear-dma";
  version = "0.1";
  src = ./aperture-linear-dma.c;
  dontUnpack = true;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    gst_all_1.gstreamer
    gst_all_1.gst-plugins-base
    libgbm
    libdrm
  ];
  buildPhase = ''
    runHook preBuild
    $CC -std=gnu11 -O2 -g -Wall -Wextra -Werror -fPIC -shared "$src" \
      $(pkg-config --cflags --libs gstreamer-1.0 gstreamer-video-1.0 gstreamer-allocators-1.0 gbm libdrm) \
      -o libgstaperturelinear.so
    runHook postBuild
  '';
  installPhase = ''
    runHook preInstall
    install -Dm755 libgstaperturelinear.so "$out/lib/gstreamer-1.0/libgstaperturelinear.so"
    runHook postInstall
  '';
  meta = {
    description = "Experimental linear DMA buffer adapter for camera GPU cropping";
    license = lib.licenses.gpl3Plus;
    platforms = lib.platforms.linux;
  };
}

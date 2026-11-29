{
  lib,
  stdenv,
  pkg-config,
  gst_all_1,
  glib,
  libyuv,
  pipewire,
}:
stdenv.mkDerivation {
  pname = "waydroid-camera-producer";
  version = "0.1.0";
  src = ./.;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    gst_all_1.gstreamer
    gst_all_1.gst-plugins-base
    glib
    libyuv
    pipewire
  ];
  dontConfigure = true;
  postUnpack = ''
    cp ${../waydroid-camera-hal/control.h} "$sourceRoot/control.h"
    cp ${../waydroid-camera-hal/profile.h} "$sourceRoot/profile.h"
  '';
  buildPhase = ''
    $CXX -std=c++17 -O2 -Wall -Wextra -Werror producer.cpp \
      $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0 glib-2.0 gio-unix-2.0 libpipewire-0.3 libyuv) -o camera-producer
  '';
  doCheck = true;
  checkPhase = ''
    $CXX -std=c++17 -O2 -Wall -Wextra -Werror target-test.cpp \
      $(pkg-config --cflags --libs libpipewire-0.3) -o target-test
    ./target-test
    $CXX -std=c++17 -O2 -Wall -Wextra -Werror planar-writer-test.cpp \
      $(pkg-config --cflags --libs gstreamer-video-1.0 libyuv) -o planar-writer-test
    ./planar-writer-test
    for args in "1920 1080 - 3840 2160 60" "1920 1080 - 1920 1080 600" "1920 1080 - 1920 1080 60x"; do
      status=0
      ./camera-producer test-camera $args || status=$?
      test "$status" -eq 2
    done
  '';
  installPhase = ''install -Dm755 camera-producer "$out/bin/camera-producer"'';
  meta = {
    description = "On-demand GPU camera relay with authenticated autofocus requests";
    license = lib.licenses.asl20;
    platforms = lib.platforms.linux;
  };
}

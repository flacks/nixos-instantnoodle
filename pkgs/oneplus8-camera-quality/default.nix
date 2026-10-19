{
  stdenv,
  lib,
  pkg-config,
  gst_all_1,
}:

stdenv.mkDerivation {
  pname = "camera-quality-statistics";
  version = "0.1";
  src = lib.fileset.toSource {
    root = ./.;
    fileset = lib.fileset.unions [
      ./statistics.c
      ./flash.c
      ./flash.h
      ./flash-test.c
      ./flash-qualify.c
    ];
  };
  nativeBuildInputs = [ pkg-config ];
  buildInputs = with gst_all_1; [
    gstreamer
    gst-plugins-base
  ];
  buildPhase = ''
    $CC -std=c11 -O2 -Wall -Wextra -Werror statistics.c \
      $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0) \
      -o camera-quality-statistics
    $CC -std=c11 -O2 -Wall -Wextra -Werror flash-qualify.c flash.c \
      $(pkg-config --cflags --libs gstreamer-app-1.0 gstreamer-video-1.0) \
      -o camera-flash-qualify
  '';
  doCheck = true;
  checkPhase = ''
    $CC -std=c11 -O2 -Wall -Wextra -Werror flash-test.c flash.c -o flash-test
    ./flash-test
  '';
  installPhase = ''
    install -Dm755 camera-quality-statistics "$out/bin/camera-quality-statistics"
    install -Dm755 camera-flash-qualify "$out/bin/camera-flash-qualify"
  '';
}

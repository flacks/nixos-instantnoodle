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
      ./exposure.h
      ./field-stream.h
      ./exposure-test.c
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
    $CC -std=c11 -O2 -Wall -Wextra -Werror exposure-test.c \
      $(pkg-config --cflags --libs gstreamer-1.0) -o exposure-test
    G_DEBUG=fatal-warnings ./exposure-test >grid.out 2>exposure.out
    test ! -s grid.out
    test "$(grep -c '^Cannot confirm change back to automatic exposure$' exposure.out)" = 2
    sed -i '/^Cannot confirm change back to automatic exposure$/d' exposure.out
    printf '%s\n' '{"exposure_us":20000,"analogue_gain":2.5}' | cmp - exposure.out
    for args in '--exposure' '--exposure 0' '--exposure -1' '--exposure 12x' \
      '--fixed-field' '--fixed-field 0' '--fixed-field abc' '--fixed-field 1 2'; do
      rc=0
      ./camera-quality-statistics $args >grid.out 2>usage.out || rc=$?
      test "$rc" = 2
      test ! -s grid.out
    done
    $CC -std=c11 -O2 -Wall -Wextra -Werror flash-test.c flash.c -o flash-test
    ./flash-test
  '';
  installPhase = ''
    install -Dm755 camera-quality-statistics "$out/bin/camera-quality-statistics"
    install -Dm755 camera-flash-qualify "$out/bin/camera-flash-qualify"
  '';
}

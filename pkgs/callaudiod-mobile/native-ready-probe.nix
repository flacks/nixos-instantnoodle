{
  stdenv,
  pkg-config,
  glib,
  libpulseaudio,
}:
stdenv.mkDerivation {
  pname = "callaudio-native-ready-probe";
  version = "0.1";
  dontUnpack = true;
  nativeBuildInputs = [ pkg-config ];
  buildInputs = [
    glib
    libpulseaudio
  ];
  buildPhase = ''
    $CC -Wall -Wextra -Werror -Wno-unused-parameter \
      -I${./.} ${./native-ready.c} ${./headset.c} ${./headset-probe.c} \
      $(pkg-config --cflags --libs gio-2.0 libpulse libpulse-mainloop-glib) \
      -o callaudio-headset-probe
    $CC -Wall -Wextra -Werror -Wno-unused-parameter \
      -I${./.} ${./native-ready.c} ${./native-ready-probe.c} \
      $(pkg-config --cflags --libs gio-2.0 libpulse libpulse-mainloop-glib) \
      -o callaudio-native-ready-probe
    $CC -Wall -Wextra -Werror -Wno-unused-parameter \
      -I${./.} ${./call-watch.c} ${./call-watch-probe.c} \
      $(pkg-config --cflags --libs gio-2.0) -o callaudio-call-watch-probe
  '';
  installPhase = ''
    install -Dm755 callaudio-headset-probe "$out/bin/callaudio-headset-probe"
    install -Dm755 callaudio-native-ready-probe "$out/bin/callaudio-native-ready-probe"
    install -Dm755 callaudio-call-watch-probe "$out/bin/callaudio-call-watch-probe"
  '';
}

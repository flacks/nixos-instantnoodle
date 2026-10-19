{
  lib,
  stdenv,
  fetchFromGitLab,
  meson,
  ninja,
  systemd,
  alsa-lib,
  dbus,
  pkg-config,
  python3,
}:

stdenv.mkDerivation (finalAttrs: {
  pname = "q6voiced";
  version = "0.3.1";

  strictDeps = true;
  __structuredAttrs = true;

  src = fetchFromGitLab {
    domain = "gitlab.postmarketos.org";
    owner = "postmarketOS";
    repo = "q6voiced";
    tag = finalAttrs.version;
    hash = "sha256-VvhDaejcvCERU8oDgsjl3IuV5a8RjkA+pH8PJRHJWJs=";
  };

  patches = [
    ./prepare-incoming-call.patch
    ./read-initial-call-state.patch
    ./retry-audio-route.patch
    ./track-call-lifecycle.patch
    ./discover-existing-calls.patch
    ./call-wake-lease.patch
  ];

  doCheck = true;
  postCheck = ''
    $CC -Wall -Wextra -Wno-unused-parameter \
      -I.. ${./call-state-test.c} \
      $(pkg-config --cflags --libs dbus-1 alsa) -o call-state-test
    ./call-state-test
    $CC -Wall -Wextra -Wno-unused-parameter \
      -I.. ${./wake-lease-test.c} \
      $(pkg-config --cflags --libs dbus-1 alsa) -o wake-lease-test
    ./wake-lease-test
    $CC -Wall -Wextra -Wno-unused-parameter \
      -I.. ${./bus-test.c} \
      $(pkg-config --cflags --libs dbus-1 alsa) -o bus-test
    python3 ${./bus-test.py} ./bus-test
  '';

  nativeCheckInputs = [
    dbus
    (python3.withPackages (ps: [ ps.dbus-next ]))
  ];

  mesonFlags = [
    # point to /etc/q6voiced/q6voiced.conf at runtime
    "--datadir=/etc"
  ];

  nativeBuildInputs = [
    meson
    ninja
    pkg-config
  ];

  buildInputs = [
    systemd
    dbus
    alsa-lib
  ];

  meta = {
    description = "Userspace daemon for the QDSP6 voice call audio driver";
    homepage = "https://gitlab.postmarketos.org/postmarketOS/q6voiced";
    license = lib.licenses.mit;
    maintainers = with lib.maintainers; [ matthewcroughan ];
    mainProgram = "q6voiced";
    platforms = lib.platforms.linux;
  };
})

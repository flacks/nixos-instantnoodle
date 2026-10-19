{ pkgs }:

let
  adapter = pkgs.callPackage ../../../pkgs/phosh-wvkbd-adapter { };
in
pkgs.runCommand "phosh-entry-im-test"
  {
    nativeBuildInputs = with pkgs; [
      dbus
      gtk3
      pkg-config
      python3
      stdenv.cc
    ];
  }
  ''
    mkdir -p src
    cp ${pkgs.phosh.src}/src/lockscreen.c src/lockscreen.c
    chmod u+w src/lockscreen.c
    patch -p1 < ${../patches/phosh-osk-entry-focus.patch}
    export FONTCONFIG_FILE=${pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; }}
    dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
      python ${./phosh-entry-im-test.py} src/lockscreen.c \
      --phoc ${pkgs.phoc}/bin/phoc \
      --keyboard ${pkgs.wvkbd}/bin/wvkbd-mobintl \
      --monitor ${adapter}/libexec/phosh-wvkbd-input-method-monitor
    touch "$out"
  ''

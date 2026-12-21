{ inputs, pkgs }:
let
  mobile = import ../oneplus8/wvkbd.nix { inherit inputs; } {
    inherit pkgs;
    inherit (pkgs) lib;
  };
  adapter = pkgs.callPackage ../../../pkgs/phosh-wvkbd-adapter { };
  base = pkgs.callPackage ../../../pkgs/phosh-mobile-minimal {
    gnome-shell-schemas = pkgs.gnome-shell;
    gnome-control-center-schemas = pkgs.gnome-control-center;
  };
  shell = base.overrideAttrs (old: {
    patches = (old.patches or [ ]) ++ [
      ../oneplus8/patches/phosh-rotated-display-cutout.patch
      ../oneplus8/patches/phosh-cutout-wifi-slot.patch
      ../oneplus8/patches/phosh-landscape-home-bar.patch
      ../patches/phosh-osk-entry-focus.patch
    ];
    mesonFlags = (old.mesonFlags or [ ]) ++ [ "-Dtests=false" ];
  });
in
pkgs.runCommand "phosh-home-bar"
  {
    nativeBuildInputs = with pkgs; [
      dbus
      grim
      gtk3
      phoc
      pkg-config
      python3
      stdenv.cc
      systemd
      wlr-randr
      xdotool
      xvfb-run
    ];
  }
  ''
    ulimit -c 0
    $CC -Wall -Werror ${./phosh-home-bar-app.c} $(pkg-config --cflags --libs gtk+-3.0) -o app
    export XDG_RUNTIME_DIR="$(mktemp -d)" HOME="$TMPDIR"
    export XDG_DATA_DIRS=${pkgs.gnome-settings-daemon}/share/gsettings-schemas/${pkgs.gnome-settings-daemon.name}
    export DBUS_SYSTEM_BUS_ADDRESS=unix:path="$XDG_RUNTIME_DIR/no-system-bus"
    export PULSE_SERVER=unix:"$XDG_RUNTIME_DIR/no-pulse"
    export FONTCONFIG_FILE=${pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; }}
    export WLR_BACKENDS=x11 WLR_RENDERER=pixman NO_AT_BRIDGE=1 GDK_BACKEND=wayland
    export PHOSH_DEBUG=fake-builtin GSETTINGS_BACKEND=keyfile
    mkdir -p "$HOME/.config/glib-2.0/settings"
    printf '[org/gnome/desktop/a11y/applications]\nscreen-keyboard-enabled=true\n\n[mobi/phosh/osk]\nignore-hw-keyboards=true\n' \
      > "$HOME/.config/glib-2.0/settings/keyfile"
    export ADAPTER=${adapter} PHOSH=${shell}/libexec/phosh
    export KEYBOARD=${mobile.system.build.oneplus8Keyboard}/bin/wvkbd-mobintl
    timeout 65 xvfb-run -a -s '-screen 0 2600x2600x24' \
      dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
      bash -c 'export TEST_DISPLAY="$DISPLAY"; phoc --no-xwayland --socket test-bar -E "python3 ${./phosh-home-bar.py}"'
    test -f passed
    touch "$out"
  ''

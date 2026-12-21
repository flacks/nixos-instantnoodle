{ inputs, pkgs }:
let
  mobile = import ../oneplus8/wvkbd.nix { inherit inputs; } { inherit pkgs; inherit (pkgs) lib; };
  adapter = pkgs.callPackage ../../../pkgs/phosh-wvkbd-adapter { };
in
pkgs.runCommand "phosh-keyboard-visibility"
  {
    nativeBuildInputs = with pkgs; [
      dbus
      grim
      gtk3
      gtk-layer-shell
      phoc
      pkg-config
      python3
      stdenv.cc
      systemd
      wlr-randr
    ];
  }
  ''
    mkdir -p src
    cp ${pkgs.phosh.src}/src/lockscreen.c src/lockscreen.c
    chmod u+w src/lockscreen.c
    patch -p1 < ${../patches/phosh-osk-entry-focus.patch}
    sed -n '/^set_entry_im_module (/,/^}/p' src/lockscreen.c > entry.inc
    $CC -Wall -Wextra -Werror -I. ${./phosh-keyboard-client.c} \
      $(pkg-config --cflags --libs gtk+-3.0 gtk-layer-shell-0) -o client
    export FONTCONFIG_FILE=${pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; }}
    export XDG_RUNTIME_DIR="$(mktemp -d)" HOME=$TMPDIR
    export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1
    export GDK_BACKEND=wayland GSETTINGS_BACKEND=memory NO_AT_BRIDGE=1
    export KEYBOARD=${mobile.system.build.oneplus8Keyboard}/bin/wvkbd-mobintl
    export ADAPTER=${adapter}
    for rotation in normal 90 270 rotate; do
      export ROTATION=$rotation
      timeout 30 dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
        phoc --no-xwayland --socket test-visibility -E "python3 ${./phosh-keyboard-visibility.py}" > "$rotation.log" 2>&1 || {
          cat "$rotation.log"
          exit 1
        }
      cat "$rotation.log"
      if [ "$rotation" = rotate ] && grep -q 'Timeout .*expired with .*configures pending' "$rotation.log"; then
        echo "Uncommitted layer configure during keyboard rotation" >&2
        exit 1
      fi
      # Phoc can exit successfully when the session fails.
      test -f "passed-$rotation"
    done
    touch "$out"
  ''

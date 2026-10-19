{ pkgs }:

pkgs.runCommand "gnome-fingerprint-target-test"
  {
    nativeBuildInputs = [
      pkgs.dbus
      pkgs.gtk4-layer-shell
      pkgs.gtk4
      pkgs.pkg-config
      pkgs.stdenv.cc
    ];
  }
  ''
    cp ${./cc-fingerprint-target.c} cc-fingerprint-target.c
    cp ${./cc-fingerprint-target.h} cc-fingerprint-target.h
    cp ${./test.c} test.c
    $CC -Wall -Wextra -Werror -Wno-unused-parameter test.c -o target-test \
      $(pkg-config --cflags --libs gtk4-layer-shell-0 gtk4) -lm
    mkdir -m700 runtime
    export XDG_RUNTIME_DIR="$PWD/runtime"
    export XDG_CACHE_HOME="$PWD/runtime"
    export XDG_STATE_HOME="$PWD/runtime"
    export FONTCONFIG_FILE=${pkgs.makeFontsConf { fontDirectories = [ pkgs.dejavu_fonts ]; }}
    export WLR_BACKENDS=headless WLR_RENDERER=pixman WLR_HEADLESS_OUTPUTS=1
    export GDK_BACKEND=wayland GSK_RENDERER=cairo GSETTINGS_BACKEND=memory
    export GTK_A11Y=none
    export TEST_RANDR=${pkgs.wlr-randr}/bin/wlr-randr
    cat > session.sh <<'EOF'
    #!${pkgs.runtimeShell}
    ${pkgs.wvkbd}/bin/wvkbd-mobintl --hidden &
    keyboard_pid=$!
    trap 'kill "$keyboard_pid"' EXIT
    ${pkgs.wlr-randr}/bin/wlr-randr --output HEADLESS-1 --custom-mode 1080x2400 --scale "$TEST_SCALE"
    ./target-test
    EOF
    chmod +x session.sh
    mkdir "$out"
    for TEST_SCALE in 2 2.5 3; do
      export TEST_SCALE
      timeout 30 dbus-run-session --config-file=${pkgs.dbus}/share/dbus-1/session.conf -- \
        ${pkgs.phoc}/bin/phoc --no-xwayland -E "$PWD/session.sh" > "test-$TEST_SCALE.log" 2>&1 || {
          cat "test-$TEST_SCALE.log"
          exit 1
        }
      cat "test-$TEST_SCALE.log"
      grep -q 'PASS: authorized optical target is drawn before readiness' "test-$TEST_SCALE.log"
      cp "test-$TEST_SCALE.log" "$out/"
      cp target-mask.png "$out/target-mask-$TEST_SCALE.png"
    done
  ''

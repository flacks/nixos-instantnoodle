{
  phosh,
  pkg-config,
  xvfb-run,
  adwaita-icon-theme,
  gdk-pixbuf,
  glib,
  librsvg,
  dbus,
  python3,
}:
phosh.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./lockscreen.patch ];
  # The focused checks below exercise the new authentication boundary directly.
  mesonFlags = (old.mesonFlags or [ ]) ++ [ "-Dtests=false" ];
  postPatch = (old.postPatch or "") + ''
    # Meson compiles the installed schema directory before postInstall.
    cp ${./mobi.phosh.fingerprint.gschema.xml} data/mobi.phosh.fingerprint.gschema.xml
    substituteInPlace data/meson.build \
      --replace-fail "schemas = ['mobi.phosh.shell.gschema.xml']" \
        "schemas = ['mobi.phosh.shell.gschema.xml', 'mobi.phosh.fingerprint.gschema.xml']"
    cp ${./fingerprint.c} src/fingerprint.c
    cp ${./fingerprint.h} src/fingerprint.h
    substituteInPlace src/fingerprint.c \
      --replace-fail '@FINGERPRINT_HELPER@' "$out/libexec/phosh-fingerprint-auth"
  '';
  postBuild = (old.postBuild or "") + ''
    $CC -Wall -Wextra -Werror ${./auth.c} -lpam -o phosh-fingerprint-auth
  '';
  nativeCheckInputs = (old.nativeCheckInputs or [ ]) ++ [
    pkg-config
    xvfb-run
    dbus
    python3
  ];
  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export XDG_DATA_DIRS="${adwaita-icon-theme}/share:''${XDG_DATA_DIRS:-}"
    export GDK_PIXBUF_MODULE_FILE="${librsvg}/${gdk-pixbuf.binaryDir}/loaders.cache"
    mkdir fingerprint-tests
    python3 ${./test-info.py} ../src/ui/lockscreen.ui fingerprint-info.ui
    cp ${./auth.c} fingerprint-tests/auth.c
    cp ${./test-auth.c} fingerprint-tests/test-auth.c
    cp ${./fingerprint.c} fingerprint-tests/fingerprint.c
    cp ${./fingerprint.h} fingerprint-tests/fingerprint.h
    cp ${./test-widget.c} fingerprint-tests/test-widget.c
    cp ${./test-enrollment.c} fingerprint-tests/test-enrollment.c
    $CC -Wall -Wextra -Werror fingerprint-tests/test-auth.c -o fingerprint-tests/auth
    ./fingerprint-tests/auth
    $CC -Wall -Wextra -Werror fingerprint-tests/test-widget.c \
      $(pkg-config --cflags --libs gtk+-3.0 gio-2.0 libhandy-1) -lm -o fingerprint-tests/widget
    mkdir fingerprint-tests/cache
    cp ${./mobi.phosh.fingerprint.gschema.xml} fingerprint-tests/mobi.phosh.fingerprint.gschema.xml
    ${glib.dev}/bin/glib-compile-schemas --strict fingerprint-tests
    export GSETTINGS_SCHEMA_DIR="$PWD/fingerprint-tests"
    G_DEBUG=fatal-warnings GSETTINGS_BACKEND=memory NO_AT_BRIDGE=1 \
      XDG_CACHE_HOME="$PWD/fingerprint-tests/cache" \
      xvfb-run -a ./fingerprint-tests/widget
    runHook postCheck
  '';
  postInstall = (old.postInstall or "") + ''
    install -Dm755 phosh-fingerprint-auth "$out/libexec/phosh-fingerprint-auth"
  '';
  doInstallCheck = true;
  installCheckPhase = (old.installCheckPhase or "") + ''
    unset GSETTINGS_SCHEMA_DIR
    export GSETTINGS_BACKEND=memory
    export XDG_DATA_DIRS="$out/share/gsettings-schemas/$name"
    test "$(${glib.bin}/bin/gsettings get mobi.phosh.fingerprint max-attempts)" = 'uint32 10'
    test "$(${glib.bin}/bin/gsettings get mobi.phosh.fingerprint unlimited-attempts)" = false
  '';
  preFixup = (old.preFixup or "") + ''
    gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : "${adwaita-icon-theme}/share")
    gappsWrapperArgs+=(--set GDK_PIXBUF_MODULE_FILE "${librsvg}/${gdk-pixbuf.binaryDir}/loaders.cache")
  '';
})

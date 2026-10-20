{
  gnome-control-center,
  callPackage,
  gtk4-layer-shell,
  python3,
  dbus,
  xvfb-run,
}:

# Keep the Bluetooth UI lifecycle correction scoped to Settings; the shell's
# Bluetooth client and active desktop need no restart for this change.
(gnome-control-center.override {
  gnome-bluetooth = callPackage ../gnome-bluetooth-mobile { };
}).overrideAttrs
  (old: {
    patches = (old.patches or [ ]) ++ [
      ./enroll-target.patch
      ./fingerprint-management.patch
      ./illumination-mask.patch
      ./session-claim.patch
      ./readable-feedback.patch
      ./sound-meter-visibility.patch
      ./sound-device-removal.patch
    ];
    nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
      dbus
      xvfb-run
    ];
    buildInputs = (old.buildInputs or [ ]) ++ [ gtk4-layer-shell ];
    postPatch = (old.postPatch or "") + ''
      cp ${./cc-fingerprint-target.c} panels/system/users/cc-fingerprint-target.c
      cp ${./cc-fingerprint-target.h} panels/system/users/cc-fingerprint-target.h
      substituteInPlace panels/system/meson.build \
        --replace-fail "'users/cc-fingerprint-dialog.c'," \
          "'users/cc-fingerprint-dialog.c', 'users/cc-fingerprint-target.c',"
      # Layer Shell must precede libwayland-client in the dynamic link order.
      substituteInPlace meson.build \
        --replace-fail 'common_deps = [' \
          "common_deps = [dependency('gtk4-layer-shell-0'),"
    '';
    postBuild = (old.postBuild or "") + ''
      (
        cd "$NIX_BUILD_TOP/$sourceRoot"
        ${python3}/bin/python3 ${./test-dialog.py} panels/system/users/cc-fingerprint-dialog.c
        ${python3}/bin/python3 ${./test-session.py} panels/system/users/cc-fingerprint-dialog.c
        export XDG_RUNTIME_DIR="$(mktemp -d)"
        ${xvfb-run}/bin/xvfb-run -a ${dbus}/bin/dbus-run-session \
          --config-file=${dbus}/share/dbus-1/session.conf -- \
          env GTK_A11Y=none GSK_RENDERER=cairo \
          ${python3}/bin/python3 ${./test-sound-meter.py} panels/sound ${./test-sound-meter.c}
        ${xvfb-run}/bin/xvfb-run -a ${dbus}/bin/dbus-run-session \
          --config-file=${dbus}/share/dbus-1/session.conf -- \
          env GTK_A11Y=none GSK_RENDERER=cairo ADW_DISABLE_PORTAL=1 GSETTINGS_BACKEND=memory \
            XDG_DATA_DIRS="$GSETTINGS_SCHEMAS_PATH" \
          ${python3}/bin/python3 ${./test-device-selection.py} panels/sound ${./test-device-selection.c}
      )
    '';
  })

{
  gnome-bluetooth,
  gsettings-desktop-schemas,
  dbus,
  gtk4,
  libadwaita,
  lib,
  python3,
  xvfb-run,
  libx11,
}:
let
  python = python3.withPackages (p: [
    p.pygobject3
    p.dbus-python
    p.python-dbusmock
  ]);
in
gnome-bluetooth.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [ ./scan-visibility.patch ];
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
    dbus
    xvfb-run
  ];
  postBuild = (old.postBuild or "") + ''
    export XDG_CONFIG_HOME="$(mktemp -d)"
    export XDG_CACHE_HOME="$(mktemp -d)"
    export XDG_RUNTIME_DIR="$(mktemp -d)"
    export XDG_DATA_DIRS="${gsettings-desktop-schemas}/share/gsettings-schemas/${gsettings-desktop-schemas.name}:''${XDG_DATA_DIRS:-}"
    export GI_TYPELIB_PATH="$PWD/lib:${gtk4}/lib/girepository-1.0:${libadwaita}/lib/girepository-1.0:''${GI_TYPELIB_PATH:-}"
    ${xvfb-run}/bin/xvfb-run -a env GTK_A11Y=none GSK_RENDERER=cairo \
      ${python}/bin/python ${./test-scan-lifecycle.py} \
      "$PWD/lib/libgnome-bluetooth-ui-3.0.so" "$PWD/lib" \
      ${lib.getLib libx11}/lib/libX11.so.6
  '';
})

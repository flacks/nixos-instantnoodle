{
  lib,
  stdenvNoCC,
  python3,
  gtk4,
  libadwaita,
  gobject-introspection,
  wrapGAppsHook4,
  pipewire,
  lxc,
  coreutils,
}:
let
  python = python3.withPackages (p: [ p.pygobject3 ]);
in
stdenvNoCC.mkDerivation {
  pname = "waydroid-call-route";
  version = "0.1";
  src = ./.;
  nativeBuildInputs = [
    gobject-introspection
    wrapGAppsHook4
  ];
  buildInputs = [
    gtk4
    libadwaita
    python
  ];
  dontBuild = true;
  doCheck = true;
  checkPhase = ''
    ${python}/bin/python3 -B -m unittest
  '';
  installPhase = ''
    mkdir -p "$out/bin" "$out/libexec" "$out/share/applications"
    cp router.py picker.py watch.py "$out/libexec/"
    # Only an explicit operator trial should load the policy.
    policy="$out/share/waydroid-call-route/wireplumber"
    mkdir -p "$policy/scripts" "$policy/wireplumber.conf.d"
    cp call-route.lua "$policy/scripts/"
    sed 's/ policy = / main = /' test.conf > "$policy/wireplumber.conf.d/80-waydroid-call-route.conf"
    grep -q ' main = ' "$policy/wireplumber.conf.d/80-waydroid-call-route.conf"
    cp org.mobilelinux.WaydroidCallRoute.desktop "$out/share/applications/"
    cat > "$out/bin/waydroid-call-route" <<EOF
    #!$SHELL
    exec ${python}/bin/python3 -B "$out/libexec/picker.py" "\$@"
    EOF
    chmod +x "$out/bin/waydroid-call-route"
    mkdir -p "$out/libexec/test"
    cat > "$out/libexec/test/python" <<EOF
    #!$SHELL
    exec ${python}/bin/python3 -B "\$@"
    EOF
    chmod +x "$out/libexec/test/python"
  '';
  preFixup = ''
    gappsWrapperArgs+=(--prefix PATH : "${
      lib.makeBinPath [
        pipewire
        lxc
        coreutils
      ]
    }")
  '';
}

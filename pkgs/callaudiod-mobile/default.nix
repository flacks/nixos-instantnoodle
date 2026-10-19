{
  package,
  python3,
  dbus,
  json-glib,
  callPackage,
  lib,
  makeWrapper,
  routeExecutor ? false,
}:

package.overrideAttrs (old: {
  patches = (old.patches or [ ]) ++ [
    ./pulse-lifecycle.patch
    ./voice-route-profile.patch
    ./source-mute-state.patch
    ./native-ready.patch
    ./route-owner.patch
    ./route-observation.patch
    ./headset.patch
    ./headset-owner.patch
    ./media-policy.patch
  ];
  postPatch = (old.postPatch or "") + ''
    cp ${./native-ready.c} src/native-ready.c
    cp ${./native-ready.h} src/native-ready.h
    cp ${./route-controller.c} src/route-controller.c
    cp ${./route-controller.h} src/route-controller.h
    cp ${./route-client.c} src/route-client.c
    cp ${./route-client.h} src/route-client.h
    cp ${./call-watch.c} src/call-watch.c
    cp ${./call-watch.h} src/call-watch.h
    cp ${./route-owner.c} src/route-owner.c
    cp ${./route-owner.h} src/route-owner.h
    cp ${./headset.c} src/headset.c
    cp ${./headset.h} src/headset.h
    cp ${./media-policy.c} src/media-policy.c
    cp ${./media-policy.h} src/media-policy.h
  '';
  nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ lib.optional routeExecutor makeWrapper;
  postInstall =
    (old.postInstall or "")
    + ''
      install -Dm644 ${./org.mobian-project.CallAudio.gschema.xml} \
        "$out/share/glib-2.0/schemas/org.mobian-project.CallAudio.gschema.xml"
      glib-compile-schemas --strict "$out/share/glib-2.0/schemas"
    ''
    + lib.optionalString routeExecutor ''
      wrapProgram "$out/bin/callaudiod" \
        --set CALLAUDIO_ROUTE_EXECUTOR /run/oneplus8-voice-route/control \
        --prefix XDG_DATA_DIRS : "$out/share/gsettings-schemas/${old.pname}-${old.version}"
    '';
  nativeCheckInputs = (old.nativeCheckInputs or [ ]) ++ [
    python3
    dbus
  ];
  buildInputs = (old.buildInputs or [ ]) ++ [ json-glib ];
  passthru = (old.passthru or { }) // {
    nativeReadyProbe = callPackage ./native-ready-probe.nix { };
  };
  doCheck = true;
  postCheck = (old.postCheck or "") + ''
    ${python3}/bin/python3 ${./.}/check.py ..
  '';
})

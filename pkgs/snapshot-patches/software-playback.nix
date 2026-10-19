# The SM8250 V4L2 H.264 decoder currently fails buffer-pool allocation.
# Limit this workaround to Camera until hardware decoding is qualified.
{
  lib,
  symlinkJoin,
  makeWrapper,
  cameraApp,
  environment ? { },
}:
symlinkJoin {
  name = "${cameraApp.name}-software-playback";
  paths = [ cameraApp ];
  nativeBuildInputs = [ makeWrapper ];
  postBuild = ''
    rm "$out/bin/snapshot"
    makeWrapper ${lib.getExe cameraApp} "$out/bin/snapshot" \
      --suffix GST_PLUGIN_FEATURE_RANK , v4l2h264dec:NONE \
      ${lib.escapeShellArgs (
        lib.concatLists (
          lib.mapAttrsToList (name: value: [
            "--set"
            name
            value
          ]) environment
        )
      )}

    # The desktop entry activates this service, so its absolute Exec path must
    # also reach the wrapper rather than bypassing the decoder workaround.
    service=share/dbus-1/services/org.gnome.Snapshot.service
    rm "$out/$service"
    substitute ${cameraApp}/$service "$out/$service" \
      --replace-fail "${cameraApp}/bin/snapshot" "$out/bin/snapshot"
  '';
  passthru = (cameraApp.passthru or { }) // {
    unwrapped = cameraApp;
  };
  inherit (cameraApp) meta;
}

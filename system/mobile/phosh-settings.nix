{
  config,
  lib,
  pkgs,
  ...
}:

let
  fingerprint = ../../pkgs/phosh-fingerprint;
in
{
  options.mobile.phosh.settingsPackage = lib.mkOption {
    type = lib.types.package;
    default = pkgs.gnome-control-center;
    description = "GNOME Settings package used in the Phosh session.";
  };

  config = {
    nixpkgs.overlays = [
      (final: previous: {
        phosh-mobile-settings = previous.phosh-mobile-settings.overrideAttrs (
          old:
          {
            patches = (old.patches or [ ]) ++ [ ./patches/mobile-settings-lockscreen-idle.patch ];
            preFixup = (old.preFixup or "") + ''
              gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : ${config.services.xserver.desktopManager.phosh.package}/share/gsettings-schemas/${config.services.xserver.desktopManager.phosh.package.name})
            '';
          }
          // lib.optionalAttrs (config.mobile.phosh.fingerprint.enable or false) {
            # The idle and touch-wake patches also extend the lock screen panel.
            postPatch = (old.postPatch or "") + ''
              patch --fuzz=0 -p1 < ${fingerprint + "/mobile-settings.patch"}
            '';
            nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
              final.dbus
              final.glib.dev
              final.xvfb-run
            ];
            postBuild = (old.postBuild or "") + ''
              xvfb-run -a dbus-run-session --config-file=${final.dbus}/share/dbus-1/session.conf -- \
                env GTK_A11Y=none GSK_RENDERER=cairo GDK_BACKEND=x11 ADW_DISABLE_PORTAL=1 \
                ${final.python3}/bin/python3 ${fingerprint + "/test-mobile-settings.py"} \
                ../src ${fingerprint + "/mobi.phosh.fingerprint.gschema.xml"}
            '';
          }
        );
      })
    ];

    environment.systemPackages = [
      config.mobile.phosh.settingsPackage
      pkgs.phosh-mobile-settings
      pkgs.gnome-sound-recorder
    ];

    # A default, not a lock: Mobile Settings remains the user's control surface.
    programs.dconf.profiles.user.databases = [
      { settings."sm/puri/phosh".enable-suspend = true; }
    ];
  };
}

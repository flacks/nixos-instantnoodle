{
  config,
  lib,
  pkgs,
  ...
}:

{
  options.mobile.phosh.settingsPackage = lib.mkOption {
    type = lib.types.package;
    default = pkgs.gnome-control-center;
    description = "GNOME Settings package used in the Phosh session.";
  };

  config = {
    nixpkgs.overlays = [
      (_final: previous: {
        phosh-mobile-settings = previous.phosh-mobile-settings.overrideAttrs (old: {
          patches = (old.patches or [ ]) ++ [ ./patches/mobile-settings-lockscreen-idle.patch ];
          preFixup = (old.preFixup or "") + ''
            gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : ${config.services.xserver.desktopManager.phosh.package}/share/gsettings-schemas/${config.services.xserver.desktopManager.phosh.package.name})
          '';
        });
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

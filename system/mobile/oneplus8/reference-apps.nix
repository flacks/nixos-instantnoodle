{
  config,
  lib,
  pkgs,
  ...
}:

{
  options.mobile.oneplus8.apps.reference.enable =
    lib.mkEnableOption "hardware reference applications";

  config = lib.mkIf config.mobile.oneplus8.apps.reference.enable {
    # Settings and Sound Recorder come from phosh-settings.nix; Camera follows
    # camera enablement. Keep these other reference apps an explicit selection.
    environment.systemPackages = [
      pkgs.loupe
      pkgs.showtime
    ]
    ++ lib.optionals config.mobile.oneplus8.gnss.enable [
      pkgs.gnome-maps
      pkgs.satellite
    ]
    ++ lib.optionals config.mobile.oneplus8.androidSensors.enable [
      (pkgs.callPackage ../../../pkgs/compass-app { })
    ];
  };
}

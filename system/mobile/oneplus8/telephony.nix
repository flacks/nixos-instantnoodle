{ config, lib, ... }:

let
  cfg = config.mobile.oneplus8.telephony;
in
{
  options.mobile.oneplus8.telephony.enable = lib.mkEnableOption "OnePlus 8 calling application";
  options.mobile.oneplus8.telephony.defaultCallVolume = lib.mkOption {
    type = lib.types.ints.between 0 100;
    default = 25;
    description = ''
      Initial call output volume in percent before the user chooses a level.
      The user's last in-call volume takes precedence and persists across calls.
    '';
  };

  config = lib.mkIf cfg.enable {
    # Calls supplies the dialer and callaudiod D-Bus activation. This does not
    # enable a carrier subscription or establish a working voice audio route.
    programs.calls.enable = true;
    programs.dconf.profiles.user.databases = [
      {
        # This is an unlocked system default; the user's dconf database wins.
        # dconf.settings is a free-form attrset, so leaf mkDefault wrappers are
        # not evaluated here. Override the typed defaultCallVolume option.
        settings."org/mobian-project/callaudio".call-volume = lib.gvariant.mkUint32 (
          builtins.div (cfg.defaultCallVolume * 65536) 100
        );
      }
    ];
    nixpkgs.overlays = [
      (final: previous: {
        # Preserve the upstream .override arguments used by the lean/fingerprint
        # wrappers rather than replacing that interface with this adapter's.
        calls = import ../../../pkgs/call-ui-routes {
          package = previous.calls;
          inherit (final) python3 dbus xvfb-run glibcLocales adwaita-icon-theme;
        };
        phosh = import ../../../pkgs/call-ui-routes {
          package = previous.phosh;
          inherit (final) python3 dbus xvfb-run glibcLocales adwaita-icon-theme;
        };
        callaudiod = final.callPackage ../../../pkgs/callaudiod-mobile {
          package = previous.callaudiod;
          routeExecutor = config.mobile.oneplus8.voicePCM.routeExecutor.enable or false;
        };
      })
    ];
  };
}

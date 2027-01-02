{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.modemWake;
  src = ../../../pkgs/oneplus8-modem-wake;
  python = "${pkgs.python3}/bin/python3";
  files = pkgs.runCommand "oneplus8-modem-wake" { nativeBuildInputs = [ pkgs.glib.dev ]; } ''
    ${python} -IBS ${src}/test-wake.py
    schema="$out/share/glib-2.0/schemas"
    mkdir -p "$schema" "$out/libexec"
    cp ${src}/mobi.phosh.modem-wake.gschema.xml "$schema/"
    glib-compile-schemas --strict "$schema"
    cp ${src}/wake.py "$out/libexec/"
  '';
  helper = "${python} -IBS ${files}/libexec/wake.py";
  user = config.services.desktopManager.phosh.user;
  # Read the operator's dconf database before systemd-sleep freezes user.slice.
  # Only an effective false can suppress wake. Never run the settings
  # backend with privileges or source the user's environment.
  prepare = pkgs.writeShellScript "oneplus8-modem-wake-prepare" ''
    set -eu
    user=${lib.escapeShellArg user}
    policy=true
    if uid=$(${pkgs.coreutils}/bin/id -u "$user") &&
       gid=$(${pkgs.coreutils}/bin/id -g "$user") &&
       [ "$uid" != 0 ] && [ -S "/run/user/$uid/bus" ] &&
       value=$(${pkgs.coreutils}/bin/timeout -k 1 3 \
         ${pkgs.util-linux}/bin/setpriv --reuid="$uid" --regid="$gid" --clear-groups \
         ${pkgs.coreutils}/bin/env -i \
         HOME=${lib.escapeShellArg config.users.users.${user}.home} \
         XDG_RUNTIME_DIR="/run/user/$uid" DBUS_SESSION_BUS_ADDRESS="unix:path=/run/user/$uid/bus" \
         GIO_EXTRA_MODULES=${pkgs.dconf.lib}/lib/gio/modules GSETTINGS_BACKEND=dconf \
         GSETTINGS_SCHEMA_DIR=${files}/share/glib-2.0/schemas \
         ${pkgs.glib.bin}/bin/gsettings get mobi.phosh.modem-wake wake-on-modem 2>&1) &&
       [ "$value" = false ]; then
      policy=false
    fi
    exec ${helper} prepare "$policy"
  '';
in
{
  options.mobile.oneplus8.modemWake = {
    enable = lib.mkEnableOption "the SDX55 suspend preference in Mobile Settings";
    defaultEnabled = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Allow modem activity to wake the suspended phone by default. Disabling
        this may cause missed calls and delayed messages or data. The setting
        covers all modem traffic. Users can change it in Mobile Settings.
      '';
    };
  };
  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion =
          config.mobile.development.sdx55FastLinkOn && config.services.desktopManager.phosh.enable;
        message = "The SDX55 wake preference requires fast link retention and Phosh.";
      }
    ];
    nixpkgs.overlays = [
      (final: prev: {
        phosh-mobile-settings = prev.phosh-mobile-settings.overrideAttrs (old: {
          patches = (old.patches or [ ]) ++ [ (src + "/mobile-settings.patch") ];
          nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
            final.dbus
            final.glib.dev
            final.xvfb-run
          ];
          postBuild = (old.postBuild or "") + ''
            xvfb-run -a dbus-run-session --config-file=${final.dbus}/share/dbus-1/session.conf -- \
              env GTK_A11Y=none GSK_RENDERER=cairo GDK_BACKEND=x11 ADW_DISABLE_PORTAL=1 \
              ${final.python3}/bin/python3 ${src}/test-mobile-settings.py \
              ../src ${src}/mobi.phosh.modem-wake.gschema.xml
          '';
          preFixup = (old.preFixup or "") + ''
            gappsWrapperArgs+=(--prefix XDG_DATA_DIRS : ${files}/share)
          '';
        });
      })
    ];
    programs.dconf.profiles.user.databases = [
      {
        lockAll = false;
        settings."mobi/phosh/modem-wake".wake-on-modem = cfg.defaultEnabled;
      }
    ];
    environment.systemPackages = [ files ];
    # Keep the parent's PCI wake policy intact. Restore even after a failed
    # pre-start, sleep veto or timeout. Keep a failed restore marker until retry.
    systemd.units."systemd-suspend.service" = {
      overrideStrategy = "asDropin";
      text = ''
        [Service]
        RuntimeDirectory=oneplus8-modem-wake
        RuntimeDirectoryMode=0700
        RuntimeDirectoryPreserve=yes
        ExecStartPre=${prepare}
        ExecStopPost=${helper} restore
      '';
    };
    system.build.oneplus8ModemWake = files;
  };
}

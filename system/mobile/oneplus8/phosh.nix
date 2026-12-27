{
  config,
  lib,
  pkgs,
  ...
}:

let
  operator = config.mobile.oneplus8.operator;
  tmpfs = {
    device = "tmpfs";
    fsType = "tmpfs";
    neededForBoot = true;
  };
in
{
  imports = [ ../phosh-resume.nix ];

  nixpkgs.overlays = [
    (_: previous: {
      gmobile = previous.gmobile.overrideAttrs (old: {
        patches = (old.patches or [ ]) ++ [ ./patches/gmobile-oneplus8-display-cutout.patch ];
      });
      phoc = previous.phoc.overrideAttrs (old: {
        patches = (old.patches or [ ]) ++ [ ./patches/phoc-display-mode.patch ];
      });
      phosh = previous.phosh.overrideAttrs (old: {
        patches = (old.patches or [ ]) ++ [
          ./patches/phosh-rotated-display-cutout.patch
          ./patches/phosh-cutout-wifi-slot.patch
          ./patches/phosh-landscape-home-bar.patch
          ./patches/phosh-settings-destinations.patch
          ./patches/phosh-battery-flow.patch
        ];
        postPatch = (old.postPatch or "") + ''
          ${pkgs.buildPackages.python3}/bin/python3 -B ${../tests/phosh-settings-destinations.py} .
        '';
      });
    })
  ];

  mobile.rootfs.useSquashfs = lib.mkForce config.mobile.oneplus8.rootfs.useSquashfs;
  mobile.generatedFilesystems.rootfs = lib.mkDefault {
    label = lib.mkForce config.mobile.oneplus8.rootfs.label;
    ext4.partitionID = lib.mkForce config.mobile.oneplus8.rootfs.partitionID;
  };

  fileSystems = lib.mkIf config.mobile.oneplus8.volatileState.enable {
    "/tmp" = tmpfs;
    "/var/log" = tmpfs;
    "/home" = tmpfs;
  };

  users.users.${operator.user} = {
    isNormalUser = true;
    description = operator.description;
    initialPassword = operator.initialPassword;
    extraGroups = [
      "dialout"
      "feedbackd"
      "networkmanager"
      "video"
      "wheel"
    ];
    openssh.authorizedKeys.keys = operator.authorizedKeys;
  };

  security.sudo = {
    enable = true;
    wheelNeedsPassword = operator.wheelNeedsPassword;
  };

  services = {
    xserver.desktopManager.phosh = {
      enable = true;
      user = operator.user;
      group = "users";
    };

    openssh = {
      enable = true;
      ports = [ 2222 ];
      settings = {
        KbdInteractiveAuthentication = false;
        PasswordAuthentication = false;
        PermitRootLogin = "no";
      };
    };

    getty.autologinUser = operator.user;
  };

  networking = {
    networkmanager.enable = true;
    firewall.allowedTCPPorts = [ 2222 ];
  };

  programs.dconf.profiles.user.databases = [
    {
      settings."org/gnome/settings-daemon/plugins/power".power-button-action = "nothing";
      locks = [ "/org/gnome/settings-daemon/plugins/power/power-button-action" ];
    }
  ];

  mobile.adbd.enable = true;

  environment.systemPackages = [ pkgs.gnome-console ];

  systemd.services."getty@tty1".enable = false;
  # getty.target requests the autovt alias even though Phosh owns tty1.
  # Mask both names so systemd does not load the alias against a masked instance.
  systemd.services."autovt@tty1".enable = false;
  # A package switch must not terminate the active phone session. The updated
  # desktop starts on the next login or boot; its D-Bus services update in place.
  systemd.services.phosh.restartIfChanged = false;
  services.logind.settings.Login.HandlePowerKey = "ignore";

  documentation.enable = false;
  mobile.quirks.supportsStage-0 = lib.mkForce false;
}

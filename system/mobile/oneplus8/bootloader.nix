{
  config,
  lib,
  pkgs,
  ...
}:

let
  cfg = config.mobile.oneplus8.bootloader;
  android = config.mobile.system.android;
  tool = pkgs.callPackage ../../../pkgs/mobile-android-boot {
    nix = config.nix.package;
  };
  metadata = {
    version = 1;
    device = config.mobile.device.name;
    hostname = config.networking.hostName;
    compatible = "oneplus,instantnoodle";
    rootUuid = config.mobile.oneplus8.rootfs.partitionID;
    partition = "boot_a";
    partitionUuid = cfg.partitionUuid;
    partitionSize = 96 * 1024 * 1024;
    minimumCapacity = 30;
    maximumTemperature = 400;
    maximumBootAttempts =
      if cfg.automaticRecovery.enable then cfg.automaticRecovery.maximumAttempts else 0;
    initrd = config.mobile.outputs.initrd;
    dtb = android.bootimg.dtb;
    header = android.bootimg;
  };
  policy = pkgs.writeText "oneplus8-boot-policy.json" (builtins.toJSON metadata);
  # An initrd cannot contain a policy referring to its own output path.
  selectionPolicy = pkgs.writeText "oneplus8-selection-policy.json" (
    builtins.toJSON (builtins.removeAttrs metadata [ "initrd" ])
  );
  installHook = pkgs.writeShellScript "oneplus8-install-boot" ''
    exec ${tool}/bin/mobile-android-boot --policy ${policy} install "$1"
  '';
in
{
  options.mobile.oneplus8.bootloader = {
    partitionUuid = lib.mkOption {
      type = lib.types.strMatching "[0-9a-fA-F]{8}(-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}";
      description = "This handset's boot_a GPT partition UUID, read and verified before enabling installation.";
    };
    enable = lib.mkEnableOption ''
      generation-bound boot installation for the encrypted OnePlus 8
    '';
    generationMenu.enable = lib.mkEnableOption "the timed retained-generation boot menu";
    generationMenu.timeout = lib.mkOption {
      type = lib.types.ints.between 1 60;
      default = 5;
      description = "Seconds before automatically booting the installed generation.";
    };
    automaticRecovery.enable = lib.mkEnableOption "bounded recovery of an unacknowledged userspace boot";
    automaticRecovery.maximumAttempts = lib.mkOption {
      type = lib.types.ints.between 1 5;
      default = 2;
      description = "Unacknowledged startup attempts before restoring the confirmed image.";
    };
    automaticRecovery.timeout = lib.mkOption {
      type = lib.types.ints.between 30 900;
      default = 180;
      description = "Seconds after the userspace timer starts for Phosh to acknowledge a trial boot.";
    };
  };

  config = lib.mkIf cfg.enable {
    assertions = [
      {
        assertion = config.mobile.oneplus8.encryptedRoot.enable;
        message = "The qualified OnePlus 8 boot installer requires the encrypted root layout.";
      }
      {
        assertion = android.bootimg.header_version == "2" && android.appendDTB == null;
        message = "The OnePlus 8 boot installer requires the separate-DTB Android v2 layout.";
      }
      {
        assertion = !cfg.generationMenu.enable || config.mobile.boot.stage-1.stage == 1;
        message = "The retained-generation menu requires stage 1 and OEM boot-image selection.";
      }
      {
        assertion = !cfg.automaticRecovery.enable || cfg.generationMenu.enable;
        message = "Automatic boot recovery requires the retained-generation menu.";
      }
    ];

    boot.bootspec.extensions."org.mobile-nixos.android.v1" = metadata;
    boot.loader.external = {
      enable = true;
      inherit installHook;
    };
    environment.systemPackages = [ tool ];
    environment.etc."mobile-nixos/boot-policy.json".source = policy;
    system.extraDependencies = lib.optionals cfg.generationMenu.enable [ selectionPolicy ];
    mobile.boot.stage-1.bootConfig = lib.mkIf cfg.generationMenu.enable {
      generationSelection = {
        timeout = cfg.generationMenu.timeout;
        hostname = config.networking.hostName;
        inherit (metadata) maximumBootAttempts;
        # This backend runs inside the mounted root. Retain its policy there,
        # without makeInitrd recursively packing its Python/Nix dependencies.
        backend = map (path: builtins.unsafeDiscardStringContext (toString path)) [
          "${tool}/bin/mobile-android-boot"
          "--policy"
          selectionPolicy
        ];
      };
    };
    systemd.services.mobile-android-boot-success = lib.mkIf cfg.automaticRecovery.enable {
      description = "Acknowledge the exact booted Mobile NixOS generation";
      wantedBy = [ "graphical.target" ];
      after = [ "phosh.service" ];
      requires = [ "phosh.service" ];
      restartIfChanged = false;
      serviceConfig = {
        Type = "oneshot";
        ExecStart = "${tool}/bin/mobile-android-boot --policy ${policy} mark-good";
      };
    };
    systemd.services.mobile-android-boot-deadline = lib.mkIf cfg.automaticRecovery.enable {
      description = "Check the bounded Mobile NixOS boot acknowledgement deadline";
      unitConfig.ConditionPathExists = "/var/lib/mobile-nixos/boot/trial.json";
      serviceConfig = {
        Type = "oneshot";
        ExecStart = "${tool}/bin/mobile-android-boot --policy ${policy} check-boot";
      };
    };
    systemd.timers.mobile-android-boot-deadline = lib.mkIf cfg.automaticRecovery.enable {
      wantedBy = [ "timers.target" ];
      # Password entry and a paused generation menu run before systemd starts.
      # Give Phosh its full allowance even after a long wait in stage 1.
      timerConfig.OnActiveSec = "${toString cfg.automaticRecovery.timeout}s";
    };
  };
}

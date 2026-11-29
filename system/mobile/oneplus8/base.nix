{
  config,
  lib,
  pkgs,
  ...
}:

let
  networkRootfsScript = pkgs.writeText "oneplus8-network-rootfs.sh" (
    builtins.replaceStrings [ "@ROOTFS_LABEL@" ] [ config.mobile.generatedFilesystems.rootfs.label ] (
      builtins.readFile ../../oneplus8-stage2/network-rootfs.sh
    )
  );
in
{
  imports = [ ./charge-threshold.nix ];

  options.mobile.oneplus8 = {
    networkRootfs.enable = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = "Fetch the phone's stage-2 squashfs over USB networking.";
    };

    rootfs = {
      label = lib.mkOption {
        type = lib.types.str;
        description = "Filesystem label exposed to the Mobile NixOS root mount.";
      };
      partitionID = lib.mkOption {
        type = lib.types.str;
        description = "UUID used for the generated root filesystem.";
      };
      useSquashfs = lib.mkOption {
        type = lib.types.bool;
        default = true;
        description = "Use the immutable squashfs plus RAM-backed Nix-store overlay.";
      };
    };

    volatileState.enable = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = "Mount home, temporary files, and logs on tmpfs.";
    };
  };

  config = {
    system.stateVersion = "26.11";

    nixpkgs.config.allowUnfreePredicate =
      pkg:
      builtins.elem (lib.getName pkg) [
        "oneplus-instantnoodle-firmware"
        "oneplus-instantnoodle-firmware-zstd"
        "oneplus8-owner-modem-firmware"
        "oneplus8-owner-runtime-firmware"
        "oneplus8-owner-sensor-firmware"
        "oneplus8-sdx55-firmware.tar.zst"
        "oneplus8-sdx55-firmware-zstd"
        "oneplus8-sdx55-firmware"
        "oneplus8-sdx55-stage1-firmware"
        "sdx55-runtime"
        "oneplus8-voice-calibration-v1.tar.xz"
        "oneplus8-voice-calibration-v2.tar.xz"
        "oneplus8-voice-modules"
        # Build-only tools for the small Waydroid media helper. The bridge
        # output rejects all runtime references to these SDK components.
        "androidsdk"
        "androidsdk-tools"
        "android-sdk-cmdline-tools"
        "android-sdk-tools"
        "android-sdk-build-tools"
        "android-sdk-platform-tools"
        "android-sdk-platforms"
        "cmdline-tools"
        "tools"
        "build-tools"
        "platform-tools"
        "platforms"
      ];

    # Neither the legacy tmpfs root nor an explicitly sized persistent phone
    # partition should be resized automatically during boot.
    boot.growPartition = lib.mkForce false;

    mobile.boot.stage-1 = {
      tasks = lib.optional config.mobile.oneplus8.networkRootfs.enable ../../oneplus8-stage2/network-rootfs-task.rb;
      contents = lib.optionals config.mobile.oneplus8.networkRootfs.enable [
        {
          object = networkRootfsScript;
          symlink = "/oneplus8-network-rootfs.sh";
        }
      ];

      usb.features = lib.mkForce [
        "adb"
        "rndis"
      ];

      fail = {
        reboot = false;
        delay = 3600;
      };

      bootConfig.log.level = "DEBUG";
    };

    mobile.beautification.silentBoot = false;
  };
}

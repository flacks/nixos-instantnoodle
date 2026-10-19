{
  config,
  lib,
  pkgs,
  ...
}:

let
  networkRootfsScript = pkgs.writeText "chimera-network-rootfs.sh" (
    builtins.replaceStrings [ "@ROOTFS_LABEL@" ] [ config.mobile.generatedFilesystems.rootfs.label ] (
      builtins.readFile ../../chimera-stage2/network-rootfs.sh
    )
  );
in
{
  imports = [ ./charge-threshold.nix ];

  # Keep the established option namespace while sharing its implementation;
  # existing boot/recovery profiles and external tooling still consume it.
  options.mobile.chimera = {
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
        "chimera-sdx55-firmware.tar.zst"
        "chimera-sdx55-firmware-zstd"
        "chimera-sdx55-firmware"
        "chimera-sdx55-stage1-firmware"
        "sdx55-runtime"
        "oneplus8-voice-calibration-v1.tar.xz"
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
      tasks = lib.optional config.mobile.chimera.networkRootfs.enable ../../chimera-stage2/network-rootfs-task.rb;
      contents = lib.optionals config.mobile.chimera.networkRootfs.enable [
        {
          object = networkRootfsScript;
          symlink = "/chimera-network-rootfs.sh";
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

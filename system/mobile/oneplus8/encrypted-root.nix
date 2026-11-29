{
  config,
  lib,
  options,
  ...
}:
let
  cfg = config.mobile.oneplus8.encryptedRoot;
  # Keep the existing Linux filesystem as a backing store during migration.
  # /run is moved into the new root by Mobile stage 1. systemd also preserves
  # /run/initramfs during shutdown, so the loop device's backing mount survives
  # until the encrypted root is unmounted.
  backing = "/run/initramfs/oneplus8-storage";
  directory = "${backing}/var/lib/mobile-nixos";
  active = cfg.enable && !config.mobile.boot.stage-1.standaloneRecovery;
  luksDevicesPath =
    if lib.hasAttrByPath [ "mobile" "boot" "stage-1" "luks" "devices" ] options then
      [
        "mobile"
        "boot"
        "stage-1"
        "luks"
        "devices"
      ]
    else
      [
        "boot"
        "initrd"
        "luks"
        "devices"
      ];
in
{
  options.mobile.oneplus8.encryptedRoot = {
    enable = lib.mkEnableOption "an encrypted root image inside the existing Linux partition";
    automaticUnlock = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Use the experimental Keymaster provider, with recovery-passphrase
        fallback. Provision encrypted-root.wrapped and an independent LUKS
        recovery keyslot before enabling this. Unlocked development firmware
        does not authenticate the boot image requesting automatic release.
      '';
    };
  };

  config = lib.mkIf active (
    lib.mkMerge [
      {
        # Special mounts precede the installed root and avoid a dependency cycle
        # through /mnt. Standalone recovery must not mount this backing partition.
        boot.specialFileSystems.${backing} = {
          device = "/dev/disk/by-uuid/${config.mobile.oneplus8.rootfs.partitionID}";
          fsType = "ext4";
          options = [
            "rw"
            "nosuid"
            "nodev"
            "noexec"
          ];
        };
        mobile.boot.stage-1.kernel.modules = [ "loop" ];
        fileSystems."/" = {
          device = lib.mkForce "/dev/mapper/mobile-root";
          label = lib.mkForce null;
          fsType = lib.mkForce "ext4";
          autoResize = lib.mkForce false;
        };
        mobile.oneplus8.keymasterUnlock = lib.mkIf cfg.automaticUnlock {
          enable = true;
          devices.mobile-root = {
            envelope = "${directory}/encrypted-root.wrapped";
            mounts = [ backing ];
          };
        };
      }
      (lib.setAttrByPath (luksDevicesPath ++ [ "mobile-root" ]) {
        device = "${directory}/encrypted-root.luks";
        fallbackToPassword = true;
      })
      # Keep compatibility with the stable Mobile input while the generic gate
      # is qualified. Once available, the backing filesystem must stay unmounted
      # during a low-battery hold, including when automatic unlock is disabled.
      (lib.optionalAttrs
        (lib.hasAttrByPath [ "mobile" "boot" "stage-1" "battery" "deferredMounts" ] options)
        {
          mobile.boot.stage-1.battery.deferredMounts = [ backing ];
        }
      )
    ]
  );
}

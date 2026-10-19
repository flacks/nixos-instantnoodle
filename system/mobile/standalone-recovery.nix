# Manual, unlocked development image. No installed-system mounts or key release.
{ lib, pkgs, ... }:
{
  mobile.boot.stage-1 = {
    standaloneRecovery = true;
    networking.enable = lib.mkForce false;
    ssh.enable = lib.mkForce false;
    usb.features = lib.mkOverride 40 [ "adb" ];
    extraUtils = [
      {
        package = pkgs.cryptsetup;
        binaries = [
          "cryptsetup"
          "veritysetup"
        ];
      }
      {
        package = lib.getBin pkgs.e2fsprogs;
        binaries = [
          "e2fsck"
          "dumpe2fs"
          "e2image"
          "resize2fs"
          "tune2fs"
        ];
      }
      {
        package = lib.getBin pkgs.util-linux;
        binaries = [
          "blockdev"
          "blkid"
          "findmnt"
          "lsblk"
          "losetup"
        ];
      }
    ];
  };
  boot.kernelParams = [ "mobile.standalone_recovery=1" ];
}

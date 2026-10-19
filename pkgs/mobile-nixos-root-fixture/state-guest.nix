{ lib, pkgs, ... }:
{
  assertions = [
    {
      assertion = pkgs.stdenv.hostPlatform.isx86_64;
      message = "The public-key encrypted-state fixture is restricted to disposable x86 VMs.";
    }
  ];
  # Only the disposable x86 fixture selects this module. Public, deliberately
  # weak test credentials and formatting commands must never reach a phone.
  boot.initrd.availableKernelModules = [
    "dm_crypt"
    "aesni_intel"
  ];
  boot.supportedFilesystems = [ "ext4" ];
  boot.initrd.extraUtilsCommands = ''
    copy_bin_and_libs ${pkgs.cryptsetup}/bin/cryptsetup
    copy_bin_and_libs ${pkgs.e2fsprogs}/bin/mke2fs
    copy_bin_and_libs ${pkgs.diffutils}/bin/cmp
  '';
  boot.initrd.postMountCommands = lib.mkAfter (builtins.readFile ./state-initrd.sh);
  systemd.services.mobile-state-canary = {
    wantedBy = [ "multi-user.target" ];
    before = [ "mobile-root-proof.service" ];
    serviceConfig = {
      Type = "oneshot";
      ExecStart = "${pkgs.coreutils}/bin/touch /run/mobile-authenticated-canary";
    };
  };
  systemd.services.mobile-root-proof = {
    requires = [ "mobile-state-canary.service" ];
    after = [ "mobile-state-canary.service" ];
    serviceConfig.ExecStart = lib.mkForce "${pkgs.python3}/bin/python3 -I ${./state-proof.py} ${./proof.py}";
  };
}

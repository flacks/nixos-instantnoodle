# Opt-in stage-1 self-test only. This adds a prerequisite to normal SwitchRoot;
# it does not authenticate the normal writable root or authorize key release.
{
  mobileSource,
  executable ? false,
}:
{ pkgs, lib, ... }:
let
  test = pkgs.callPackage ../../pkgs/mobile-boot-trust-test/stage1.nix {
    inherit mobileSource executable;
  };
in
{
  mobile.boot.stage-1 = {
    # The default BusyBox bundle also installs losetup/unshare/blockdev.
    # Install these after it so the required util-linux options survive.
    extraUtils = lib.mkAfter [
      { package = test.verifier; }
      {
        package = pkgs.cryptsetup;
        binaries = [ "veritysetup" ];
      }
      {
        package = lib.getBin pkgs.lvm2;
        binaries = [ "dmsetup" ];
      }
      {
        package = pkgs.util-linux;
        binaries = [
          "unshare"
          "findmnt"
          "losetup"
          "blockdev"
        ];
      }
    ];
    contents = [
      {
        object = test.fixtures;
        symlink = "/etc/mobile-boot-trust-fixtures";
      }
      {
        object = "${test.applet}/fixture.mrb";
        symlink = "/applets/mobile-stage1-trust.mrb";
      }
    ]
    ++ lib.optional executable {
      object = test.execConfig;
      symlink = "/etc/mobile-exec-fixture.json";
    };
    tasks = [ ./boot-trust-fixture.rb ];
  };
}

{
  debugRequest ? false,
}:
{
  config,
  lib,
  pkgs,
  ...
}:
let
  cfg = config.hardware.embeddedSdx55.bootTransfer;
  inhibitor = config.networking.hostName + "-sleep-inhibit.service";
  qualification = pkgs.callPackage ../../pkgs/embedded-sdx55-boot/qualification.nix {
    supervisor = config.system.build.embeddedSdx55Boot;
  };
in
{
  assertions = [
    {
      assertion = cfg.enable && cfg.recoverDebugMode && cfg.recoveryMethod == "rc2-power-cycle";
      message = "Held-startup qualification requires the diagnostic RC2 boot owner.";
    }
  ];
  system.build.embeddedSdx55BootQualification = qualification;
  systemd.services.embedded-sdx55-boot-transfer = {
    description = lib.mkForce (
      if debugRequest then
        "Qualify embedded SDX55 boot-owned recovery after a debug-mode request"
      else
        "Qualify embedded SDX55 boot-owned recovery from held startup"
    );
    bindsTo = [ inhibitor ];
    after = [ inhibitor ];
    serviceConfig = {
      ExecStart = lib.mkForce (
        "${qualification}/bin/embedded-sdx55-boot-qualification"
        + lib.optionalString debugRequest " --request-debug"
      );
      StateDirectory =
        if debugRequest then "embedded-sdx55-debug-qualification" else "embedded-sdx55-qualification";
      StateDirectoryMode = "0700";
    };
  };
}

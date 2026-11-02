{ pkgs, base }:
let
  operational = base.eval.extendModules {
    modules = [
      {
        hardware.embeddedSdx55 = {
          operationalRecovery.enable = true;
          bootTransfer.enable = true;
        };
        mobile.oneplus8 = {
          gnss.enable = true;
          ims.enable = true;
          voiceRuntime = {
            enable = true;
            prepareAtBoot = true;
          };
          voicePCM = {
            enable = true;
            routeExecutor.enable = true;
          };
        };
      }
    ];
  };
  # The systemd loader runs on x86 without building/executing ARM commands.
  template = pkgs.writeText "operational-ModemManager.service" (
    builtins.unsafeDiscardStringContext operational.config.systemd.units."ModemManager@.service".text
  );
in
{
  operational-unit-loading = pkgs.runCommand "operational-modem-unit-loading" {
    nativeBuildInputs = [ pkgs.python3 pkgs.systemd pkgs.coreutils ];
  } ''
    python3 -B ${./operational-units.py} ${template}
    touch "$out"
  '';
}

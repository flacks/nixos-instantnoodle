{ lib, pkgs, ... }:
let
  recorder = pkgs.callPackage ../../pkgs/sdx55-handoff-trace { };
  voiceOwners = [
    "oneplus8-voice-prepare"
    "oneplus8-voice-runtime"
    "oneplus8-voice-pcm"
    "oneplus8-voice-route"
  ];
in
{
  mobile.development.pcieControllerRebind = true;
  system.build.sdx55HandoffTrace = recorder;
  systemd.services =
    lib.genAttrs voiceOwners (_: {
      # Keep the complete voice packages available, but publish no mailbox until
      # the observer has qualified modem startup and the operator releases this.
      unitConfig.ConditionPathExists = "/run/sdx55-handoff-allow-voice";
    })
    // {
      embedded-sdx55-boot-transfer = {
        wants = [ "sdx55-handoff-trace.service" ];
        after = [ "sdx55-handoff-trace.service" ];
      };
      sdx55-handoff-trace = {
        description = "Observe embedded modem firmware-to-runtime handoff";
        after = [ "sys-kernel-tracing.mount" ];
        serviceConfig = {
          Type = "notify";
          ExecStart = "${recorder}/bin/sdx55-handoff-trace --seconds 300";
          TimeoutStartSec = 15;
          TimeoutStopSec = 10;
          RuntimeMaxSec = 315;
          Restart = "no";
          UMask = "0077";
          LimitCORE = 0;
        };
      };
    };
}

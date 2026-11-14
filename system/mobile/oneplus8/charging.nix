{
  config,
  lib,
  options,
  pkgs,
  utils,
  ...
}:
let
  cfg = config.mobile.oneplus8.charging;
  safety = config.mobile.oneplus8.batterySafety;
  supported = lib.hasAttrByPath [ "mobile" "hardware" "charging" "oneplus8HigherCurrent" ] options;
  bootSupported =
    lib.hasAttrByPath [ "mobile" "hardware" "charging" "oneplus8BootInputCurrent" ] options
    && lib.hasAttrByPath [ "mobile" "boot" "stage-1" "battery" "externalPower" ] options;
  earlyHigher = cfg.enable && cfg.applyDuringBoot && cfg.mode == "higher";
  kernel = config.mobile.boot.stage-1.kernel.package;
  features = kernel.features or { };
  helper = pkgs.callPackage ../../../pkgs/oneplus8-charging-policy { inherit kernel; };
  executable = "${helper}/bin/oneplus8-charging-policy";
  attribute = "/sys/class/power_supply/pm8150b-charger/input_current_limit";
  device = "${utils.escapeSystemdPath "/sys/class/power_supply/pm8150b-charger"}.device";
in
{
  options.mobile.oneplus8.charging = {
    enable = lib.mkEnableOption ''
      the shared guarded OnePlus 8 charging-ceiling policy. The
      selected kernel must support the paired higher-current hardware opt-in
    '';
    mode = lib.mkOption {
      type = lib.types.enum [
        "standard"
        "higher"
      ];
      default = "higher";
      description = ''
        Requested input ceiling: standard is 900 mA and higher is 1.8 A at
        fixed 5 V. The driver may use a lower rate for the source, temperature
        or charge threshold. applyDuringBoot also selects early intent. This mode
        persists declaratively; it does not change charge thresholds or the
        user's desktop power profile
      '';
    };
    applyDuringBoot = lib.mkOption {
      type = lib.types.bool;
      default = true;
      description = ''
        Apply higher-mode intent in the kernel before root unlock, and allow
        power-aware boot admission after measured input and battery conditions
        remain sufficient. False retains the 900 mA stage-1 request and the
        ordinary capacity gate, applying higher mode only in stage 2.
      '';
    };
  };

  config = lib.mkIf cfg.enable (
    lib.mkMerge [
      {
        assertions = [
          {
            assertion =
              !earlyHigher
              || (
                bootSupported
                && (features.qcomSmbxBootInputRequest or false)
                && (kernel.qcomSmbxBootInputCurrent or 900000) == 1800000
              );
            message = "OnePlus 8 charging during boot requires matching Mobile NixOS boot-input support; select applyDuringBoot = false for stage-2-only policy.";
          }
          {
            assertion =
              supported
              && (features.qcomSmbxHigherCurrent or false)
              && (features.qcomSmbxHigherCurrentDtb or false);
            message = "OnePlus 8 charging requires a Mobile NixOS source/kernel with paired higher-current support.";
          }
          {
            assertion = safety.watchdogAFP;
            message = "OnePlus 8 charging requires watchdog AFP protection.";
          }
          {
            assertion = safety.holdBalance;
            message = "OnePlus 8 charging requires held-current accounting.";
          }
          {
            assertion = safety.sleepMonitor;
            message = "OnePlus 8 charging requires charging sleep monitoring.";
          }
        ];
      }
      (lib.optionalAttrs bootSupported {
        mobile.hardware.charging.oneplus8BootInputCurrent = if earlyHigher then 1800000 else 900000;
        mobile.boot.stage-1.battery.externalPower = {
          enable = earlyHigher;
          charger = "pm8150b-charger";
        };
      })
      (lib.optionalAttrs supported {
        mobile.hardware.charging.oneplus8HigherCurrent = true;
        services.udev.extraRules = ''
          ACTION=="add", SUBSYSTEM=="power_supply", KERNEL=="pm8150b-charger", TAG+="systemd", ENV{SYSTEMD_ALIAS}="/sys/class/power_supply/pm8150b-charger", ENV{SYSTEMD_WANTS}+="oneplus8-charging-policy.service"
        '';
        systemd.services.oneplus8-charging-policy = {
          description = "Apply the guarded OnePlus 8 charging ceiling";
          # Coldplug covers an already-present charger at boot. The device owns
          # registration/removal; multi-user boot never waits for missing hardware.
          wantedBy = [ ];
          restartIfChanged = true;
          stopIfChanged = true;
          bindsTo = [ device ];
          after = [
            device
            "systemd-udev-trigger.service"
          ];
          before = [ "phosh.service" ];
          unitConfig.ConditionPathExists = attribute;
          serviceConfig = {
            Type = "oneshot";
            RemainAfterExit = true;
            Restart = "no";
            User = "root";
            ExecStart = "${executable} ${cfg.mode}";
            # Absence or changed identity is reported by the helper, with no
            # write to another owner and no shutdown recovery/retry loop.
            ExecStop = "-${executable} standard";
            TimeoutStartSec = "15s";
            TimeoutStopSec = "15s";
            UMask = "0077";
            # An empty list emits no directive; an empty string resets the set.
            CapabilityBoundingSet = "";
            LockPersonality = true;
            NoNewPrivileges = true;
            PrivateDevices = true;
            PrivateTmp = true;
            ProtectClock = true;
            ProtectControlGroups = true;
            ProtectHome = true;
            ProtectKernelModules = true;
            ProtectKernelTunables = true;
            ProtectSystem = "strict";
            ReadWritePaths = [ "-${attribute}" ];
            RestrictAddressFamilies = [ "AF_UNIX" ];
            RestrictNamespaces = true;
            RestrictRealtime = true;
            RestrictSUIDSGID = true;
            SystemCallArchitectures = "native";
          };
        };
      })
    ]
  );
}

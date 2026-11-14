{ config, lib, ... }:

let
  cfg = config.mobile.oneplus8.batterySafety;
in
{
  options.mobile.oneplus8.batterySafety = {
    watchdogAFP = lib.mkEnableOption ''
      PM8150B automatic fault protection when the monitored input watchdog expires
    '';

    holdBalance = lib.mkEnableOption ''
      experimental signed charge accounting while USB powers the system at a
      charge threshold. Requires a kernel with qcom_smbx hold_balance support;
      gauge-derived charge estimates do not replace voltage or thermal guards
    '';

    sleepMonitor = lib.mkEnableOption ''
      experimental alarm-backed charging checks during system sleep. Requires
      watchdog AFP and wake-capable source monitoring. Threshold holding and
      USB configured-current input are cut during sleep; this does not provide
      continuous battery bypass or automatic re-sleep
    '';
  };

  config = {
    # Shared startup policy: hold depleted boot before root unlock and apply
    # the same demand-based governor during charging and normal operation.
    mobile.boot.stage-1.battery.enable = lib.mkDefault true;
    mobile.boot.stage-1.applyCpuFreqGovernor = lib.mkDefault true;
    powerManagement.cpuFreqGovernor = lib.mkDefault "schedutil";

    assertions = [
      {
        assertion = !cfg.holdBalance || cfg.watchdogAFP;
        message = "OnePlus 8 charge balance accounting requires watchdog AFP protection.";
      }
      {
        assertion =
          !cfg.holdBalance
          || (config.mobile.boot.stage-1.kernel.package.features.qcomSmbxChargeBalance or false);
        message = "OnePlus 8 charge balance accounting requires kernel support for qcom_smbx.hold_balance.";
      }
      {
        assertion = !cfg.sleepMonitor || cfg.watchdogAFP;
        message = "OnePlus 8 sleep charging monitoring requires watchdog AFP protection.";
      }
      {
        assertion =
          !cfg.sleepMonitor
          || (config.mobile.boot.stage-1.kernel.package.features.qcomSmbxSleepMonitor or false);
        message = "OnePlus 8 sleep charging monitoring requires kernel support for qcom_smbx.sleep_monitor.";
      }
    ];

    # AFP protects admitted input. Charge balance accounting is a separate
    # opt-in while limited-source holding and lifecycle behavior are qualified.
    # Boolean module parameters accept a missing value as true. Keep the
    # three protections while saving six bytes of the OEM command-line budget.
    boot.kernelParams =
      lib.optional cfg.watchdogAFP "qcom_smbx.watchdog_afp"
      ++ lib.optional cfg.holdBalance "qcom_smbx.hold_balance"
      ++ lib.optional cfg.sleepMonitor "qcom_smbx.sleep_monitor";
  };
}

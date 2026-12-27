# Offline tests only: no firmware loading, device access, reboot or deployment.
{ pkgs }:
{
  portable-diagnostics =
    pkgs.runCommand "instantnoodle-portable-diagnostic-tests"
      {
        nativeBuildInputs = [
          pkgs.python3
          pkgs.stdenv.cc
        ];
      }
      ''
            export PYTHONDONTWRITEBYTECODE=1
            python3 -B ${../system/mobile/oneplus8}/tests/sensor-restore.py
            python3 -IBS ${../pkgs/mobile-android-boot}/test_boot_trials.py
            python3 -B ${../pkgs/qcom-secure-state-probe}/test.py
            python3 -B ${../pkgs/qseecom-utc-probe}/test.py
            python3 -B ${../pkgs/sdx55-handoff-trace}/test.py
            python3 -B ${../pkgs/sdx55-handoff-trace}/test_kernel_log.py
            python3 -B ${../pkgs/mobile-nixos-root-fixture}/physical-proof-test.py
            python3 -B ${../system/nixos/modules/services/oneplus8-fingerprint-development}/test_prepare.py
            python3 -B ${../system/nixos/modules/services/oneplus8-fingerprint-development}/test_calibration.py
            python3 -IB ${../pkgs/oneplus8-camera-tuning}/test_restore_calibration.py
            python3 -IB ${../.}/pkgs/waydroid-offline-images/test_prepare.py
        python3 -B ${../.}/tests/mobile-nixos-rebuild.py
            touch "$out"
      '';
}

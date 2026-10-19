{ config, lib, ... }:

let
  governor = config.powerManagement.cpuFreqGovernor;
  validGovernor = governor != null && builtins.match "[a-z][a-z0-9_-]*" governor != null;
in
{
  options.mobile.boot.stage-1.applyCpuFreqGovernor = lib.mkEnableOption ''
    the NixOS CPU frequency governor from initial kernel policy registration,
    including battery charging holds before stage 2. The selected governor
    must be built into the target kernel; the normal NixOS cpufreq service
    applies the same selection after the root filesystem is mounted
  '';

  config = lib.mkIf config.mobile.boot.stage-1.applyCpuFreqGovernor {
    assertions = [
      {
        assertion = validGovernor;
        message = "Early CPU frequency policy requires powerManagement.cpuFreqGovernor to name one governor.";
      }
      {
        assertion =
          !validGovernor
          ||
            builtins.filter (lib.hasPrefix "cpufreq.default_governor=") config.boot.kernelParams == [
              "cpufreq.default_governor=${governor}"
            ];
        message = "Early CPU frequency policy must not conflict with another cpufreq.default_governor kernel parameter.";
      }
    ];

    # The stage-2 service alone starts too late for a pre-unlock charging hold.
    # Keep one governor selection instead of independent boot/desktop values.
    boot.kernelParams = lib.optional validGovernor "cpufreq.default_governor=${governor}";
  };
}

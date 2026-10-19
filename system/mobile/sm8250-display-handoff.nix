{ config, lib, ... }:

{
  imports = [
    ./sm8250-display-providers.nix
    ./sm8250-kernel-fixes.nix
  ];

  # Use the selected kernel for both boot payloads. The family default refers
  # to its untransformed package and otherwise builds a second full kernel
  # just to obtain the same device tree.
  config.mobile.system.android.bootimg.dtb =
    lib.mkForce "${config.mobile.boot.stage-1.kernel.package}/dtbs/qcom/sm8250-oneplus-instantnoodle.dtb";
}

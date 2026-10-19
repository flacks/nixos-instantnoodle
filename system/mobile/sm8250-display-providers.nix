{ lib, ... }:

{
  # SM8250 DISPCC consumes the USB3/DP combo PHY's DP clocks. MDSS then
  # attaches to DISPCC's power domain before its own driver probe runs.
  # Keep this supplier chain available during kernel init: a large initrd
  # can otherwise delay module loading past the deferred-probe deadline.
  mobile.kernel.structuredConfig = [
    (helpers: {
      PHY_QCOM_QMP = lib.mkForce helpers.yes;
      PHY_QCOM_QMP_COMBO = lib.mkForce helpers.yes;
      TYPEC = lib.mkForce helpers.yes;
      DRM_AUX_BRIDGE = lib.mkForce helpers.yes;
    })
  ];
}

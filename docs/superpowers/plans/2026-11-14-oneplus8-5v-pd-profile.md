# Fixed-5 V PD input ceiling implementation plan

The [charging design](../specs/2026-11-14-oneplus8-adaptive-current-pd-warp-design.md)
describes the source and hardware requirements. The [capability map](../../oneplus8-charging-capabilities.md)
summarizes subsequent measurements. The stock project 19821 board declares
3 A USB/PD input, one battery and charger overvoltage/recovery thresholds of
5.9/5.5 V.

1. Select a device capability of either 1.8 A or 3 A. Keep the 2 A battery
   ceiling independent and keep early-boot intent at 1.8 A. Test weaker source
   advertisements, unsupported contracts, entry/retention temperatures, cutoff
   readbacks and restoration. The ordinary legacy USB budget stays unchanged.
2. Expose `mobile.oneplus8.charging.maximumInputCurrent` through the module and
   bind its request to the matching driver and device tree. Check selection,
   reversal, repeated application and compensation. A previously constructed
   voice kernel must retain all unrelated patches and carry its selected
   charging DT exactly once.
3. Run the actual-C fixtures against the patched driver, verify the built DTB
   and module on native ARM, and evaluate the full configuration. Qualify the
   3 A input ceiling on a suitable fixed-5 V source before enabling it on a
   handset. Higher-voltage PD and Warp require separate hardware evidence.

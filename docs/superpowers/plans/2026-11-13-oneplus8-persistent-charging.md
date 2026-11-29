# Shared persistent charging implementation plan

The [design](../specs/2026-11-13-oneplus8-persistent-charging-design.md)
describes the original fixed-5 V policy. See [charging policy](../../charging-policy.md)
and [charging capabilities](../../oneplus8-charging-capabilities.md) for the
current configuration, measured limits and subsequent 3 A profile.

1. Add a default-off device-tree selection for paired 1.8 A input and 2 A
   battery-current allowances in the Mobile NixOS device kernel. Test both
   patch selections, capability metadata and the ordinary 900 mA startup path.
2. Bind the stage-2 helper to the loaded driver, board device tree and exact
   selected module note. A valid higher request can result in a lower
   effective rate. Never retry to defeat a limit. Test identity mismatches,
   short writes, failed readback, removal and guarded compensation.
3. In `system/mobile/oneplus8/charging.nix`, associate the oneshot with the
   matching power-supply device. Handle boot coldplug and later registration.
   Device absence must not delay boot. An unrelated configuration switch must
   not reapply the requested ceiling.
4. Evaluate disabled, standard and higher mode selections and inspect the built
   native ARM helper and module note. Before qualifying hardware, verify the
   selected DT, kernel, unit and fallback. Test lower-rate restoration across
   disconnect, suspend and policy changes on the target.

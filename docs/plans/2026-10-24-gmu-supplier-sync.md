# GMU supplier-state handoff on OnePlus 8

A OnePlus 8 booted with unused-domain handling enabled. GCC and GPUCC each retain exactly one available, driverless consumer: the GMU. Five device-less boot-on GCC domains remain on because generic PM domains retain boot-on state until provider sync.

## Source and scope

Use Akhil P Oommen's 2026-05-13 five-patch RFT series, preserving original authorship and links. Exact source is kernel7.1.9 plus the current production stack. Patches1–4 apply without fuzz; patch5 needs adaptation to existing __free(device_node) ownership. Keep all existing handoff, modem and audio fixes. Add one default-off mobile.development.gmuSupplierSync option in system/mobile/sm8250-kernel-fixes.nix. No change to the default clocks/regulators policy. The test configuration combines the already-running CPU ACTIVE_ONLY and removed pd_ignore_unused with this option.

## Sequential slices and verification

1. Add an actual-source C regression fixture (system/mobile/tests/gmu-supplier-sync.{py,c}) proving GMU platform registration/component lifecycle, propagation of failed probe, skip_gpu handling and unregister symmetry. Run against old source and preserve expected missing-driver failure.
2. Replay production intersecting patches in a fresh artifact source tree, import all five upstream patches with scoped node ownership preserved. Trace GPU-before-GMU bind and reverse teardown, failure unwinds, runtime PM and devfreq initialization. Add focused failure/ownership cases as each boundary is addressed. Never use dummy binding or a global sync timeout.
3. Wire default-off Nix option, patches and fixture into the kernel postPatch gate; evaluate default/extended variants and deduplication. Preserve exact attribution of upstream and local adaptations. Run source tests, narrow existing DRM tests, diff checks and local source review.
4. Integrate a verified source commit into the canonical public configuration checkout before production evaluation. Build on native ARM with the target kernel’s persistent ccache wrapper. Inspect generated image and retained fallback.
5. Prepare one test image with pinned dependencies. Readiness requires new GMU binding, both providers synced, unchanged working service owners and no initial graphics faults; separately report all five domain transitions. No power saving claim without a later approved measurement.

## Uncertainties

Upstream series is RFT; boot success on another SoC is not OnePlus8 qualification. Cross-device drvdata and reverse teardown need review. Native harness proves bounded driver-code paths, not GPU firmware initialization, rendering, runtime races or energy use. Retain current known-working system/image and no automatic second reboot.

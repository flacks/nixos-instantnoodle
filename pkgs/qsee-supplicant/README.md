# QSEE filesystem service

This pins the upstream QSEE filesystem supplicant and trusted application
loader. Build with `nix build .#qsee-supplicant`; the upstream protocol,
notification and application acquisition tests run during the build.

The local patch fixes the result offset for reads using an invalid file handle.
FS read replies place their result after the data buffer; the generic error
helper put it inside the data instead. A regression test checks the read result
and `EBADF`. Host replay also verifies full reads of Chimera's calibration files
without placing those private fixtures in this repository or the Nix store.

This package does not enable a service. It requires the separate QSEECOM TEE
kernel driver and its listener request loop. Use the matching checked kernel
and `qseecom-tee-module`; older diagnostic kernels cannot dispatch these
callbacks. Uncertain completion still retains resources and requires recovery.

For OnePlus 8 fingerprint development, use an isolated private state directory
seeded with that phone's verified factory calibration copies. Do not point the
daemon at Android's persist or enrollment storage. Keep device calibration,
fingerprint templates and other private objects outside the Nix store and Git.
Successful host protocol tests do not establish trusted application delivery,
calibrated capture, enrollment or desktop authentication.

A monitored OnePlus 8 trial on 2026-09-24 registered both listeners and delivered
both factory calibration files in full to the signed G5 app. Its algorithm flag
changed from 0 to 1, and the isolated files retained their original digests.
The app shut down before the daemon, listener withdrawal completed, and both
modules unloaded without quarantine. This validates calibration delivery.
Later client tests passed illuminated image-quality processing and trusted-app
signing-key exchange. Credential authorization, enrollment and authentication
remain unfinished. The FS and GPFS listeners do not implement the separate
RPMB service; calibration delivery alone does not establish Gatekeeper storage
readiness. See the matching
`qseecom-tee-module/README.md` for the hardware proof boundary.

The upstream README installed under `share/doc/qsee-supplicant` describes the
state directory, listener protocols and required kernel interface.

The local `--once` option stops with a nonzero result after the first transport
error. Use it for monitored hardware diagnostics; default retry behavior is
unchanged. The main-loop test covers failure, success, signal termination,
argument order and the ordinary retry path.

## NixOS service

The flake exports `nixosModules.qsee-supplicant`. Import it and configure
`module.services.qsee-supplicant` to use the listener as a persistent service:

```nix
module.services.qsee-supplicant = {
  enable = true;
  stateDirectory = "qsee-supplicant"; # Below /var/lib, root-only.
  # Enable only for the matching UFS device, when its trusted apps need RPMB.
  rpmbDevice = "/dev/bsg/0:0:0:49476";
};
```

The caller must arrange the checked TEE kernel module before service startup
and seed the private directory with this handset's own state. The module does
not provision calibration, credentials, firmware or a fingerprint enrollment.
It uses systemd readiness, mode 0700 state, restricted filesystem/device access
and `--once` with no automatic restart after an uncertain transport failure.
RPMB access defaults to disabled. The module is opt-in and is not yet enabled
in either phone's normal configuration.

Crystal has now completed enrollment, template save and fresh-app matching
with the RPMB-capable provider and corrected GPFS transfer limit. The live
provider also loads the same enrollment from Crystal's encrypted root at
`/var/lib/oneplus8-fingerprint-development/state`; activation across reboot
and desktop authentication remain unfinished. See the fingerprint client's
protocol notes for exact positive and negative capture evidence.

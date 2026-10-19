# OnePlus 8 G5 client

This development client moves the proven sensor and algorithm command sequence
from the kernel probe to the standard TEE interface. It loads the signed
`gfp9608` application through a privileged session, acquires it through a client
session, and drops the loader reference before issuing commands. The final
client close shuts down the owned application.

Build `packages.aarch64-linux.oneplus8-fingerprint-client` natively. The client
requires the matching checked TEE module, including exact request/response
alias support, the power module, and the filesystem daemon with private factory
calibration copies. Firmware must be available as `gfp9608.mdt` and its segments.
No service, PAM rule or normal phone profile is enabled by these packages.

The diagnostic kernel, boot image, system and matching modules are available
under `hydraJobs.<host>-fingerprint-transport-{kernel,bootimg,system}`,
`hydraJobs.<host>-fingerprint-power` and `hydraJobs.<host>-qseecom-tee-module`,
where `<host>` is `chimera` or `crystal`. Each uses that handset's normal kernel
baseline and encrypted-root configuration. Provision calibration from the
handset being tested; credentials and private sensor state are not transferable.

Chimera previously supported fingerprint enrollment in Android, but the owner
reports shattered glass over its sensor. Crystal's intact display makes it the
current capture and enrollment development target. Crystal's quality scores were
87 with a finger and 13 uncovered; valid area was 100 in both cases. These
factory metrics support further testing but do not establish matching or liveness.

Crystal completed enrollment and saved one fingerprint after correcting the
GPFS transfer limit. The firmware requests 515,824 bytes, while the protocol
transfers at most 500 KiB per reply. Version 0.2.2 caps the transfer and reports
its actual count, matching
[Qualcomm's handler](https://github.com/qualcomm/minkipc/blob/d60a85d90776ecb3badeff2598974e46212d231b/listeners/libfsservice/gpfs/gpfs.c).
The previous listener rejected these requests with `EINVAL`, producing G5 write
status 1037 despite successful capture.

The corrected hardware run accepted 17 samples and saved the 547,414-byte
primary template and firmware backup. It also saved 600,679 bytes of automatic
calibration state. A fresh trusted-app session loaded the stored fingerprint
and returned the same finger ID with clean cleanup. Private development state
was copied and verified entirely on Crystal's encrypted root at
`/var/lib/oneplus8-fingerprint-development`. The live NixOS-generated provider
now uses that encrypted state, and its template inventory and existing
Gatekeeper credential verification passed. Client 0.11.1 subsequently matched that saved fingerprint in a fresh
app session, rejected a different finger with status 1008, and rejected an
uncovered circle with image-quality status 1014. Token identity and request
fields passed; cryptographic HMAC verification was not performed. Automatic provider startup, saved-template reload and existing credential
verification subsequently passed across a Crystal reboot. Later desktop work
added placement-driven enrollment, matching, deletion and Phosh unlock. No
private image, template or credential contents were exported.

Version 0.16.0 requires independent token authentication by resident Keymaster
for every normal match. A disposable key requires fingerprint authentication
for its secure user ID on each operation. Keymaster's Begin handle becomes the
sensor challenge; Finish must accept the returned token, and operation and
sensor cleanup must succeed before the client can report a match. The adapter
rejects legacy results marked `token_hmac_verified=0`. This requires the UTC
listener enabled in the shared fingerprint development configuration; absent
or failed Keymaster authentication cannot fall back to token-field checks.
The change does not establish verified boot or protect against a compromised
kernel or privileged authentication service.

Commands:

- `verify-token-sample USER_ID HANDLE_FILE valid|mac|identity|stale`: diagnostic
  matching with Keymaster's trusted Begin handle as the fingerprint challenge.
  Requires the optical preview and deliberate finger placement. `valid` requires
  successful HAT authentication and operation consumption. The other modes
  require rejection of a flipped MAC bit, changed identity, or the unchanged
  token from a consumed operation submitted to a fresh operation. Every mode
  performs one capture; tokens and keys are wiped and never printed. Negative
  tests report diagnostic proof results, never `fingerprint_result=match`.
- `match-sample USER_ID HANDLE_FILE`: reload the saved Linux enrollment and
  capture one illuminated frame for matching. Requires the preview and a fresh
  finger-placement confirmation. It reads only the private Gatekeeper handle
  for the expected secure user ID; it does not verify or enroll a credential.
  The response must identify an enumerated finger, the selected group and
  sensor, and a token bound to a fresh Keymaster operation. Success requires
  Keymaster to verify the token and consume that operation, followed by clean
  resource release; only then is `token_hmac_verified=1` reported. The desktop
  adapter calls this same path after a new contact on its visible sensor target.
- `initialize`: wake, prepare, detect, initialize the sensor and initialize the
  algorithm. Missing factory calibration (algorithm flag zero) is an error.
  Successful commands also report the initialization reply's authentication-token
  requirement and minimum image-quality/valid-area scores. This only reads the
  returned configuration; it does not change the enrollment policy.
- `capture`: the same initialization, then prepare capture and read one frame
  inside the trusted app. It neither exports an image nor controls illumination;
  the separate panel diagnostic has now been tested around this command.
- `quality`: initialize, request bounded panel illumination, then run one factory
  capture and feature-quality command. It restores brightness before closing the
  app and releasing power. Run only with the matching preview already showing
  its black surface and white sensor circle. Metrics are reported only after a
  valid reply, illumination still active at completion, and successful cleanup.
  Compare them with the runtime policy, while remembering that the factory
  metrics are independent maxima and do not prove enrollment or a match.
- `power-off`: retry board cleanup after an interrupted client, once the
  transport is healthy and all application sessions have closed.
- `token-key`: initialize the sensor and algorithm, request a wrapped signing
  key from resident Keymaster while G5 remains loaded, then deliver that envelope
  through G5 core command 10. The message stays in RAM and is wiped afterward.
  This checks trusted-app key exchange; it does not request an image, enroll a
  credential or fingerprint, illuminate the display, or verify an identity.
- `authorize-enrollment USER_ID SECRET_FILE HANDLE_FILE`: relay the signing key,
  select the isolated Linux group, obtain G5's challenge, verify the existing
  Linux Gatekeeper credential, and submit its token to G5. Clear the challenge
  and release resources afterward. This authorization chain passed on Chimera
  with the firmware's authentication requirement enabled.
- `enrollment-sample USER_ID SECRET_FILE HANDLE_FILE`: authorize as above, then
  capture one illuminated frame and process one enrollment sample. Requires
  the preview and finger placement. Report the returned finger ID and remaining
  count only after successful processing and cleanup. Host tests and the first
  physical sample on Chimera passed. It closes the app
  afterward and does not retain a session for further samples or explicitly
  save a fingerprint template.
- `enrollment-session USER_ID SECRET_FILE HANDLE_FILE`: authorize once and keep
  G5 loaded for up to ten minutes. With the preview visible, send one `sample`
  line on standard input per deliberate finger placement. Each sample uses its
  own bounded illumination interval and reports the remaining count. Send
  `save` only after that count reaches zero, or `cancel` to discard the session.
  A duplicate-area (1047), low-quality (1014), or insufficient-area (1013)
  response retains earlier progress and requests a new
  placement. EOF, timeout, malformed input, a changed finger ID or any other
  failed command ends the session without saving. The client caps the session
  at 96 attempts, including rejected samples, and never retries a template write.
  Credential and token buffers are wiped before it waits for input. The first
  hardware session accepted three samples before a duplicate-area rejection
  cancelled it. The revised client retained progress through duplicate-area
  replies on hardware. An uncovered-circle control also returned that status,
  so those Chimera readings do not establish useful fingerprint discrimination.
  Crystal subsequently completed enrollment and template storage with the
  corrected GPFS listener.
  Template files use the provider’s configured private state directory.
- `inventory USER_ID`: initialize G5, relay its signing key, select the isolated
  Linux group, start its authentication context, enumerate templates, query the
  authenticator ID, and cancel. It requires neither a finger nor illumination.
  The firmware may reconcile stored templates during enumeration, including
  restoration from backup. The client rejects oversized counts, wrong groups,
  duplicate or unwritten IDs, and a missing authenticator ID for a nonempty
  inventory. It reports only the count and finger IDs after successful cleanup.


- `delete-template USER_ID FINGER_ID`: remove one template from the isolated
  Linux group. Requires no finger, illumination or enrollment credential. The
  caller must provide an existing nonzero 32-bit finger identity; zero (the
  firmware's delete-all selector), UINT32_MAX and malformed numbers are rejected
  before opening hardware. A valid initial inventory is required. An absent
  target succeeds without sending a removal command. The reply must name only
  the selected group/finger; a second inventory must equal the original set with
  exactly that finger removed. Authenticator, cancellation and shutdown checks
  must also succeed before the client reports deletion. A failure after the
  removal command can mean that deletion occurred but could not be confirmed;
  retrying the same identity is safe. Exact firmware analysis shows primary and
  backup template removal. Crystal passed fresh-app inventory, rejection of the
  deleted finger and continued unlocking with retained thumbs. This is not a
  guarantee of forensic overwrite of flash storage.

The outer request and response reference the same 64-byte extent. One separate
4 KiB nested memref carries ordinary commands. Quality uses a 390,312-byte
packet in a separate 393,216-byte memref; only this command exposes that larger
extent. Responses must pass outer status,
nested status, command identity and metadata checks before another command runs.
The client wipes mapped memory before releasing it. These are cacheable user
pages; the checked kernel separately retains private TZ buffers after uncertain
completion. A transport failure is never retried automatically.

Stop application clients before the filesystem daemon. The client powers down
only after closing app sessions and checking both transport recovery flags.
The power module also requires a successful lookup proving the app absent. It
retains board ownership if the client dies. Keep the diagnostic kernel selected
for iteration; a successful test does not require a generation rollback or a
reboot. Quarantined secure-world ownership still requires recovery.

`test.c` executes the real client with ioctl and system-call doubles. It checks
the full command sequence and memref layout, loader/client ownership transfer,
calibration gating, command failures, cleanup order and quarantined retention.
Native builds run it with UBSan. Hardware tests passed calibrated initialization,
internal capture, explicit panel illumination, factory quality processing and
clean app and power release. The first quality capture returned image quality
45 and valid area 100. The first enrollment sample was accepted with 30 samples
remaining. Crystal later completed enrollment, template save and fresh-app inventory.
Crystal has passed native GNOME enrollment, both-thumb Phosh unlock, wrong-finger
rejection and explicit single-template removal through Settings. See [PROTOCOL.md](PROTOCOL.md)
for the metric interpretation and next protocol boundaries.

The quality test keeps temporary image and feature data inside the trusted app
and reports only two metrics and its suspected-fake indicator. No enrollment,
template save or authentication command is sent. All mapped reply memory is
wiped, including unused space in the large packet. Missing calibration, an
unfinished reply or an expired illumination interval fails the test. The
kernel's two-second deadline also applies if the process exits unexpectedly.

## Credential interface

The package also provides `oneplus8-gatekeeper-client`, using the same TEE
session and memory helpers as the fingerprint client. It requires the checked
module loaded with `allow_keymaster=1` and never powers the sensor.

- `lookup` establishes a privileged reference to resident `keymaster64`, transfers
  it to a client session and closes both references without an app command.
- `token-key OUTPUT` requests legacy Keymaster command `0x205` for authenticator
  type two. Its signed fingerprint recipient must already be loaded. It
  validates the response and saves the 256-byte wrapped-key
  envelope in a new mode-0600 file only after cleanup succeeds. Use an output
  in a private RAM directory: this envelope belongs to the current boot.
  Existing paths are never overwritten. Logs contain status and length only.
- `reject-invalid-token` creates an ephemeral HMAC-SHA256 key bound to test SID
  one and per-operation fingerprint authentication. It begins an operation and
  submits a correctly framed token with a deliberately invalid, all-zero MAC.
  Success requires Keymaster's authentication rejection (-26), consumption of
  the operation (-28 on abort), clean transport and successful session cleanup.
  A transport error with the same numeric value cannot count as rejection.
  The key, token and output remain in RAM and are wiped. No existing credential,
  enrollment or disk-unlock configuration is accessed. This checks rejection
  only; positive HAT verification and mutation tests remain necessary before
  requiring cryptographic verification in desktop authentication.

The signing key stays inside the trusted environment; the exported envelope
is intended for the configured fingerprint app's decapsulation operation.
Retrieving it does not provide a credential-authentication token or authorize
enrollment by itself. This client does not create credentials, alter boot
configuration, access Android enrollment, or claim a working unlock path.

`keymaster-test.c` exercises the actual client against the installed legacy
request layout, including malformed offsets and lengths, application and
transport errors, cleanup failures, interrupted/short writes and refusal to
overwrite existing output. All shared memory is wiped on release. Hardware
qualification found `keymaster64` resident. The key request returned
`0xff000fff` without G5, then succeeded with G5 held by `qsee-app-loader`,
returning 152 wrapped bytes. App release, sensor power release and service health
passed without a reboot. The combined fingerprint `token-key` action then
passed all six commands and cleanup in 568 ms, including G5's acceptance of the
fresh envelope. Host and native ARM tests cover both app sessions, wrapped
message validation, delivery and failure cleanup.

`oneplus8-gatekeeper-credential` provides the separate legacy credential path:

- `enroll USER_ID SECRET_FILE NEW_HANDLE_FILE` creates a credential for a
  deliberately selected Linux ID. Fresh enrollment replaces any credential
  already stored for that ID; never use it as an automatic recovery step.
- `verify USER_ID CHALLENGE SECRET_FILE HANDLE_FILE NEW_TOKEN_FILE` verifies
  that credential once and returns the challenge-bound token.

IDs must lie in `[2000000, 3000000)`, outside the qualified stock Android
daemon's range. Inputs must be private regular files owned by the caller.
Outputs are reserved exclusively before sending a command. Empty or partial
files remain on failure for inspection; no credential operation or positive
retry-delay reply is retried automatically. A working RPMB listener is required
for Chimera's storage path. No boot-state setter or delete-all command is used.

Chimera's generated test credential at ID 2001000 enrolled and verified through
RPMB. The combined G5 authorization then passed all ten commands and cleanup.
Crystal has its own credential at ID 2002000, with the same authorization chain
qualified. Crystal’s active state and own credentials are retained on its encrypted root
under `/var/lib/oneplus8-fingerprint-development/{state,gatekeeper}`. Chimera’s
development fixture remains in RAM. These handset-local credentials are
development provisioning, separate from the Linux login password. Crystal has
subsequently passed persistent startup and the Phosh/PAM checks below.

## Desktop integration boundary

Chimera currently runs Phosh 0.54.0, with the two existing resume patches.
The running executable matches the phone configuration's evaluated package;
the separate `phosh` flake input is not its source. This version starts its
PAM authentication only after a nonempty PIN submission and has no dedicated
fingerprint flow. Its conversation callback also rejects an informational-only
PAM message. Enabling `services.fprintd` alone will not deliver the desired
fingerprint unlock experience.

The phone configuration pins fprintd 1.94.5 and libfprint 1.94.10. The opt-in
[Goodix adapter](../libfprint-goodixtee/README.md) extends udev discovery to the
actual misc power device and exposes trusted-app operations through fprintd.
Crystal's existing left-thumb enrollment now matches through that service.
The opt-in [Phosh integration](../phosh-fingerprint/README.md) now provides a
cancellable sensor target and PAM authentication. On Crystal, enrolled thumbs
unlock, an unenrolled finger stays rejected, and PIN fallback works. Keymaster
authenticates each matching token against a fresh operation before the backend
reports success. Native GNOME enrollment and single-finger removal also passed.
These results do not qualify Chimera's damaged display. Account checks and PIN
fallback remain mandatory; no unconditional session-unlock API is used.

## Persistent development startup

`hydraJobs.crystal-fingerprint-runtime-{system,bootimg,kernel}` adds declarative
startup to the retained transport kernel. The opt-in shared module loads the
checked TEE frontend with the resident Keymaster interface, validates the
handset’s private calibration and known signed firmware, and starts the
filesystem/RPMB listeners using encrypted state. It does not enroll credentials
or enable PAM. The normal handset configurations remain separate.

Provision the nine `gfp9608` firmware files under the private development
directory’s `firmware/` child. Startup verifies their sizes and SHA-256 digests
and exposes them through `/lib/firmware`; it refuses conflicting destinations.
Firmware and state remain on the handset. The power helper now permits reuse
after proven trusted-app shutdown and complete board release. Failed or
incomplete cleanup still blocks reuse; it must not be bypassed by a new request.

The first runtime deployment passed automatic startup after reboot, loaded the
same saved fingerprint in a fresh app session and verified the existing
Gatekeeper credential. No RAM state restoration or credential re-enrollment was
needed. The kernel, initrd and boot image were unchanged; only the system
profile was updated. This validates service/state restoration, not lock-screen
authentication. A subsequent physical match through fprintd passed on the same
boot using the restored state.

`hydraJobs.crystal-fingerprint-backend-{system,bootimg,kernel}` additionally loads
the reusable power helper, maps existing handset-local user credentials and
installs the standard fprintd service. Crystal retained this system without a
reboot or boot-image change. All existing PAM files remained unchanged. The
left-thumb match used a privileged diagnostic front end; an independent
unprivileged desktop-user check passed Claim and Release without requesting a
scan. That backend-only milestone was followed by the qualified Phosh/PAM
unlock integration described above. Native enrollment lighting remains under
refinement; the complete lock-screen surround is physically accepted.

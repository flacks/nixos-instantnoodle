# Goodix G5 TEE adapter

This opt-in libfprint adapter connects the OnePlus 8's checked TEE client to
fprintd. It discovers the actual `oneplus8-fingerprint-power` misc device;
it does not fabricate a USB, HID or SPI device. The flake packages use the
phones' pinned libfprint and fprintd versions.

The separate client owns sensor power, signed trusted-app sessions, optical
illumination and cleanup. The adapter runs a fixed client executable from the
Nix store. SIGTERM requests cooperative cancellation; the adapter waits for the
client to exit before completing the operation. A successful match requires a
validated finger identity, a matching terminal result and successful process
exit. A firmware rejection or image-quality retry cannot become a match.

The root-owned `/etc/oneplus8-fingerprint/users.conf` maps Linux usernames to
their existing, handset-local development credentials. The example uses the login `mobile` and an illustrative group ID. Each installation
must use the ID associated with its provisioned Gatekeeper credential.

```ini
[mobile]
Group=1001
Handle=/var/lib/oneplus8-fingerprint-development/gatekeeper/linux-test-handle.bin
Secret=/var/lib/oneplus8-fingerprint-development/gatekeeper/linux-test-secret.bin
```

The file contains paths, not secret contents. Credentials and trusted-app state
remain private on the encrypted phone filesystem. The adapter creates no
credentials and does not import Android templates. A print's stored group must
match the configured user. Identify operations accept candidates from only one
user and return only an identity present in that candidate set.
An empty candidate set returns no match without starting the client, allowing
fprintd's duplicate check before the first enrollment.

The implementation supports enrollment, verification, identification,
cancellation and single-template deletion. Deletion checks the stored identity
against the configured user, runs the fixed client without touch or illumination,
and completes only after a matching acknowledgment and successful client exit.
Malformed replies, failed cleanup and cancellation remain errors. Device storage
is advertised explicitly because fprintd uses that feature to invoke deletion;
general template listing and delete-all are not exposed by the adapter.

Current fprintd removes its host reference even if device deletion fails, then
returns `PrintsNotDeletedFromDevice`. Such an error must not be presented as
successful template erasure: the trusted template may remain, although the
removed host reference can no longer authorize matching. On September 25, 2026, the test handset passed deletion of a disposable right index
finger: fresh-app inventory omitted that identity, the deleted finger could not
unlock, and both retained thumbs still unlocked. The explicit native Settings
Remove action completed without error. This verifies trusted-app deletion, not
forensic erasure of flash cells.

The adapter requires a root-owned `/etc/oneplus8-fingerprint/touch.ini` naming
the touchscreen input node and its physical sensor geometry. It checks the
input name and absolute coordinate ranges before opening a read-only monitor.
It never grabs the input device or records touch coordinates. The Nix module
supplies a stable udev alias, shared geometry and access to that input node.

Enrollment, duplicate checking and verification wait for one contact over the
sensor. A contact must last 150 ms; only one capture is permitted until a new
contact arrives. Incomplete frames, multiple contacts and presses outside the
sensor cannot trigger a scan. Lost input synchronization requires a refreshed
state and a lift before continuing. There is no periodic capture timer. The
optical algorithm still decides image quality and identity; a touchscreen
contact is only a placement signal.

The desktop must show the white optical target before requesting a scan. The
shared Phosh/PAM integration has passed left-thumb unlock, wrong-finger rejection
and PIN fallback on the test handset. Native GNOME enrollment has saved the right thumb
with placement-driven scanning and duplicate-placement retries; both thumb
labels persist in fprintd and the new identity has matched through the adapter.
The helper checks the returned token fields and requires independent HMAC
verification inside Keymaster for a fresh operation bound to the configured
secure user ID. The adapter accepts only `token_hmac_verified=1`, a matching
identity, a successful helper exit and clean resource release. Legacy
field-only results, failed verification and incomplete cleanup cannot unlock.

The native build runs upstream libfprint tests, strict result-parser tests and
tests of this actual adapter against an isolated subprocess fixture. The fixture
is compiled into a test executable only; it never discovers hardware or invokes
the real client. These cover success, another finger, no match, poor quality,
missing identity, unverified tokens, inconsistent exit status, cleanup failure, cancellation,
repeated operations, saved enrollment and single-template deletion. Deletion
tests include wrong-group or invalid identities, absent targets, failed helpers,
malformed or duplicate acknowledgments, cancellation and reuse after failures. A pipe-backed input fixture also
checks waiting without a finger, cancellation before capture, one scan per
contact and a subsequent placement within the same enrollment. The input-state
tests cover complete frames, slot reuse, multiple contacts, geometry and lost
synchronization. Physical checks remain necessary for the complete paths.

On the test handset, an unprivileged process in the active desktop user's manager also
passed Claim and Release under the unchanged Polkit policy, without requesting
a scan. Native enrollment subsequently used that ordinary authorization path.
After a recoverable operation error, retry completed in the same Settings
process without abandoning its device claim.

Enrollment progress uses the sensor's completed-stage count. A single capture
can advance several stages; the adapter emits one notification per newly
completed stage because fprintd's EnrollStatus signal does not carry its numeric
position. Repeated progress never adds another success notification, and final
completion requires a saved template, clean shutdown and two fresh verified
matches to that exact new template. Training occupies 32 stages and confirmation
the final two. This keeps the native GNOME progress display aligned with the
backend's complete operation.

A newly saved template is provisional. The adapter waits for a lift and new
contact for each confirmation attempt, using the ordinary Keymaster-verified
matching helper. Matching an existing finger cannot confirm the new one. Five
attempts or 60 seconds bound confirmation; failure or cancellation removes only
the provisional identity before reporting an error. Existing enrollments are
never used as cleanup targets.

Before permitting save, the adapter durably journals the new identity under
`/var/lib/fprint/goodixtee-pending`, with private ownership and permissions. An
interruption or failed deletion retains this marker; the next enrollment first
removes that exact provisional identity. Malformed or unsafe state prevents
another enrollment, rather than guessing which template to delete. The journal
contains no image, template, credential or authentication token. Successful
confirmation removes the marker before returning the new print to fprintd.
This validates immediate usability; it cannot guarantee recognition under every
future placement, light condition or change to damaged cover glass.

Enrollment capacity errors use fprintd's normal `enroll-data-full` result.
The test handset's trusted app rejected another enrollment with status 1007 after five
fingers were saved. Its installed error table names this
`GF_ERROR_REACH_FINGERS_UPLIMIT`; `algo_enroll_start` returns it when the stored
finger count reaches its configured limit. The client preserves this specific
status and the adapter reports `FP_DEVICE_ERROR_DATA_FULL` after helper cleanup.
It does not delete any existing finger or classify this as a disconnected reader.

The confirmation fixtures cover rejected and wrong-identity matches, unverified
tokens, bad cleanup, cancellation after one independent match, held-contact
rejection, failed deletion followed by recovery, and private journal validation.
Physical acceptance of this new confirmation phase remains pending.

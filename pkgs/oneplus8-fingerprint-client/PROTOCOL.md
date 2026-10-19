# G5 enrollment and image processing

These findings combine static inspection of Chimera's installed OnePlus 8
firmware with the explicitly identified hardware tests below. The analysis
ELF SHA-256 is
`92347f64b15c628ae4b4085721bb647fff68c5b033df0da9598087f1ec431bbd`.
Addresses below are RVAs; the Ghidra exports add `0x100000`.

## Enrollment authorization

The core pre-enrollment command, module 1000 command 2, returns a challenge
at nested offset 32 in a 40-byte packet. Core enrollment, command 3, consumes
a 69-byte hardware authentication token at offset 33 in a 108-byte packet.
The core copies it into its own state before checking authorization.

`gf_config_init_by_chip_type` initializes the authorization flag at config
offset `0x1c` to one. With that flag set, core enrollment calls the checker at
RVA `0xe570`. The checker validates the challenge condition, computes the
expected HMAC, and compares all 32 authentication bytes. A separate call mode
checks token age. On 2026-09-24, the initialized sensor returned this flag as
one. Enrollment therefore needs the authentication path; the runtime policy
does not provide a token-free enrollment mode.

This fits the [Android fingerprint HAL contract](https://android.googlesource.com/platform/hardware/interfaces/+/refs/heads/android16-release/biometrics/fingerprint/2.1/IBiometricsFingerprint.hal):
pre-enrollment creates a challenge, while credential verification supplies the
authentication token. [Gatekeeper](https://source.android.com/docs/security/features/authentication/gatekeeper)
performs credential verification inside the trusted environment. Linux needs a
legitimate authorization path before enabling enrollment.

The similarly named `gf_so_get_auth_token_pdu` and `gf_so_load_auth_token` handle
a nine-byte serialization: marker `0xf5` and an eight-byte value. They are not
the 69-byte hardware authentication token. The core's HMAC-key setup packet is
yet another interface, passing a 256-byte envelope to `gf_set_hmac_key` at RVA
`0x4aa4`. That function extracts an offset and length and calls
`qsee_decapsulate_inter_app_message` through PLT RVA `0x330`, verified against
its dynamic relocation. It stores a nonzero unwrapped key inside the app.
This is a wrapped message between trusted apps, not a plaintext key setter.
The installed Keymaster command `0x205` produces this message. On 2026-09-24,
Chimera returned 152 wrapped bytes while the signed G5 app was resident, and
G5 accepted the envelope through core command 10. A later Linux Gatekeeper
credential enrollment and verification succeeded through RPMB, returning a
58-byte handle and a 69-byte token. At 20:59 UTC, G5 also accepted a fresh token
bound to its own challenge and authorized enrollment with its authentication
requirement still enabled. All ten commands and cleanup passed in 568 ms.

## Installed Gatekeeper route

The Android B vendor base libraries were extracted read-only on 2026-09-24.
They differ from the older Android observation backup, so the current files
were analyzed separately. Their qualified SHA-256 identities are:

- Gatekeeper HAL: `b2e9921a3eb91eff7edc7211816a71fd6863bf68d7e5a89a68e533047bc54711`.
- Keymaster device utilities: `b4a8585f9cf832a8c3203b0c272f447ccee85fab947b82fd816219f7b87d641a`.
- Keymaster A firmware: `cffa195a6b2ec30774f343b6b9f6e8058449f2194b85dc2349e55105993ac260`;
  the installed partition still matches the earlier backup.

The stock service's initialization path opens `keymaster`, not a separate
Gatekeeper firmware file. Its utility constructor also tries `keymaster64`;
Chimera's boot firmware exposes that latter name. A live lookup of `keymaster`
returned `-ENOENT`, consistent with the earlier firmware version probe and the
existing disk-key-release driver's use of `keymaster64`. Linux must use the
resident registry name rather than infer it from the stock initialization call.
The device-utils legacy predicate is API major less than five and minor zero.
Chimera's earlier runtime version reply was API 4.0, TA 4.558, selecting legacy
commands `0x1001` and `0x1002`. The related enuma port's CBOR commands `0x21001`
and `0x21002` are a different branch. Do not infer packet compatibility from
the shared Qualcomm platform alone.

Both legacy requests have a 32-byte, little-endian header. Variable bytes are
appended without rounding; offsets are relative to the request start.

| Command | Header after the command word |
| --- | --- |
| Enroll `0x1001` | User ID, old-handle offset/length, old-password offset/length, new-password offset/length; all are u32. |
| Verify `0x1002` | u32 user ID, u64 challenge, handle offset/length and password offset/length as u32. |

For fresh enrollment the old fields are all zero. The stock client only
includes old credentials when both handle and password are supplied. Replies
start with status, followed by a relative offset and length. The actual
firmware returns a 58-byte opaque password handle at offset 12, requiring at
least 70 response bytes. Verify returns the 69-byte hardware authentication
token at offset 12, requiring at least 81 response bytes. A positive verify
status represents a retry delay; it must not be treated as success or retried
in a tight loop. The token contains mixed byte orders defined by the Android
authentication-token ABI, so preserve its returned bytes.

The command table dispatches enrollment to RVA `0x4778` and verification to
`0x51e4`; both request storage initialization. The credential store is a
12 KiB region with a 512-byte header and 92 records of 128 bytes. Lookup at
RVA `0x1fe8c` first matches the full u32 user ID, then finds an empty record.
Fresh enrollment for an existing ID replaces that credential. Updates write
a whole 512-byte sector, including adjacent records. A Linux user-ID namespace
and a qualified storage path are therefore prerequisites for preserving
Android credentials; a disposable password alone does not establish isolation.

Storage initialization at RVA `0x263b4` selects secure storage or its SFS
fallback; the latter uses `gk_sfs_file`. The Gatekeeper initializer at RVA
`0x25ee4` can create that file or initialize the secure-storage header. These
are stateful operations. The current fingerprint filesystem service and its
calibration copies do not yet establish a working Gatekeeper store. The
verification error path at RVA `0x4dc8` retries a failed storage update inside
the trusted app, making storage readiness necessary before a live verify.

Keymaster command `0x205`, handler RVA `0x22a38`, accepts an eight-byte request
containing the command and authenticator type. Type two selects the fingerprint
recipient through `qsee_cfg_getpropval` (`fpta_name`, fallback `fingerprint`).
It wraps the same internal token-signing key used by Gatekeeper using
`qsee_encapsulate_inter_app_message`; the response contains status,
offset 12, length and wrapped bytes. A live request without G5 returned
`0xff000fff`. With `gfp9608` resident, it returned 152 wrapped bytes in the
256-byte envelope. The combined client then delivered that fresh envelope to
the initialized G5 app in a 284-byte core-command-10 packet, at offset 28.
All six commands and cleanup passed in 568 ms. The final
`fingerprint_token_key_accepted=1` report follows successful session and power
release; the signing key is never exposed to Linux as plaintext.

The checked TEE frontend now supports references to resident `keymaster64`
through the root-only, opt-in `allow_keymaster=1` path. It does not load or shut
down the boot-owned app. Ordinary owned apps, including G5, still shut down on
last close. Host lifecycle tests and native module compilation passed; the
module was replaced live against the unchanged kernel. No reboot was needed.
The combined client keeps G5 resident while requesting the message and wipes
the envelope after delivery. Boot configuration, Android credentials and
enrollment storage were not changed by that key-exchange test. The later
credential transaction is described below.

### Credential namespace and storage readiness

The opt-in `oneplus8-gatekeeper-credential` client implements the qualified
legacy enroll and verify packets. It accepts only user IDs in
`[2000000, 3000000)`, reads credentials from private regular files, and reserves
an exclusive result file before issuing a command. Fresh enrollment has no
old handle or password; it must only be used for a deliberately chosen Linux
ID. It never retries a credential operation or a positive retry-delay reply.
On failure it retains the empty or partial result file so the caller must
inspect the outcome before another attempt. A successful verify checks the
returned token's version, challenge and password-authenticator type, but its
MAC must still be checked by the fingerprint trusted app.

The RPMB listener's target discovery, counter exchange and registration passed
on Chimera without changing its kernel or rebooting. It runs alongside FS and
GPFS. At 20:51 UTC on 2026-09-24, fresh enrollment for Linux ID 2001000 returned
a 58-byte handle with status zero and successful cleanup. The callback log
recorded reads of 34 and 14 frames, followed by a successful authenticated
write. A subsequent correct-credential verification returned a 69-byte token
with the requested challenge and password-authenticator type; it made one
further successful write. No SFS fallback file appeared, and no services failed.
This establishes actual Gatekeeper enrollment and verification through RPMB.
The later combined test establishes G5 token acceptance as well, and the first
physical sample subsequently passed. Saved templates and matching remain
untested. See
[the listener protocol](../qsee-supplicant/RPMB.md) for geometry, packet bounds
and uncertain-write handling.

The Android B system-base `gatekeeperd` was extracted through a read-only map,
without mounting userdata or applying its snapshot overlay. Its SHA-256 is
`477dfd9d5a05d6261ac368a38f3975587dd37ea41edcebef60bf967df1ecf106`.
`GateKeeperProxy::adjust_userId` at RVA `0x6228` checks an unsigned input below
1,000,000 and adds 1,000,000 only for a GSI. Both enrollment and verification
call it. The instructions confirm the bound and conditional addition, matching
the [AOSP namespace separation](https://android.googlesource.com/platform/system/core/+/refs/heads/android11-release/gatekeeperd/gatekeeperd.cpp).
A dedicated Linux range above 2,000,000 can therefore avoid this stock daemon's
IDs. This establishes a namespace design, not an inventory of existing secure
records or a guarantee about arbitrary other firmware. Do not reuse Android
IDs or invoke the stock daemon's delete-all initialization path.

The installed Keymaster command table marks `0x1001` and `0x1002` with storage
initialization required. `0x205` has that flag clear, so successful key exchange
does not prove credential storage readiness. At RVA `0x263b4`, the initializer
queries RPMB enablement, opens device type 3 and opens the Keymaster and
Gatekeeper partitions. Missing partitions can be created. The Gatekeeper
partition ID is `0x474b3232`, with 24 sectors of 512 bytes. The fallback branch
depends on the storage result and a secure-state query; an unlocked bootloader
alone does not establish that SFS will be selected. Selection is cached in the
resident app.

Chimera's retained kernel has BSG and UFS BSG enabled, with `CONFIG_RPMB` and
`CONFIG_CHR_DEV_SG` disabled. It nevertheless exposes the RPMB well-known LUN
through `/dev/bsg/0:0:0:49476` (SCSI type 30). A bounded counter-only probe used
the standard SECURITY PROTOCOL OUT/IN sequence, protocol `0xec`, specific value
one, and 512-byte frames, as in [SanDisk's UFS utility](https://github.com/SanDisk-Open-Source/ufs-utils/blob/dev/scsi_bsg_util.c).
The first request returned Unit Attention, sense key 6 / ASC `0x29` / ASCQ zero.
A single repeat then completed with zero transport statuses and residuals,
response type `0x0200`, result zero, matching random nonce and counter 62,413.
The probe only reads the counter. It cannot program a key, read credential
records or write data. The response MAC was not verified, so this proves the
counter transport, not authenticated Gatekeeper storage access.

The subsequent listener and credential tests supersede the counter-only
milestone as described above. The generated Linux test secret, opaque handle
and token remain in root-private files under `/run/oneplus8-gatekeeper` on
Chimera. They were not exported to documentation or artifacts. Do not rerun
fresh enrollment against this ID merely because a wrapper exited or a file is
missing: inspect the recorded transaction first. No Android credential ID,
RPMB key programming, delete-all operation or boot-state setter was used.

`authorize-enrollment USER_ID SECRET_FILE HANDLE_FILE` completed the G5 check.
It keeps the fingerprint app resident, relays the wrapped signing
key, selects the isolated logical path `/data/vendor/fpdata/mobile-nixos`,
obtains a fresh pre-enrollment challenge, verifies the Linux credential, and
passes the unchanged token to core command 3. It then clears the challenge
with post-enrollment and closes both apps' Linux references and sensor power.
This command does not capture images, process enrollment samples or save a
fingerprint template. Host tests cover the complete command sequence, wrong
challenge, retry-delay, authorization failure and cleanup paths.

`enrollment-sample USER_ID SECRET_FILE HANDLE_FILE` extends this flow with one
capture and enrollment-processing call before post-enrollment. It uses the
qualified capture preparation and frame-read packets under illumination, then
turns illumination off before algorithm command 1. It does not explicitly
save a template or keep a session alive for additional samples. At this stage
the first physical sample has passed; a complete enrollment still needs the
retained multi-sample session.

## Processing a captured image

An internal frame-read success establishes transport and sensor completion.
It does not establish usable ridge detail or successful feature extraction.

Algorithm module 1001 command 1 invokes enrollment processing. The generic
dispatcher accepts 44 bytes, but the installed Delmar callback reads beyond
that prefix. The stock HAL allocates and sends 56 bytes, including a byte at
offset 52; use the actual variant's layout. The callback requires an active
template, processes internal raw data, and updates enrollment progress. A
zero remaining count is meaningful only after those prerequisites succeed.
The installed callback returns group ID at offset 28, finger ID at 32, and
a u16 remaining-sample count at 40; offsets 44 and 48 contain the per-part
processing statuses for the single sensor. `gf_algo_do_enroll` writes these
IDs after feature registration. The sample client initializes output IDs,
remaining count and per-part statuses to sentinels so an untouched reply
cannot be mistaken for successful completion. It requires the selected group,
a returned finger ID and a nonnegative signed-16-bit remaining count.

Algorithm command 4 copies the 208-byte performance structure at offset 32.
Although its generic dispatcher accepts 160 bytes, this variant needs at
least 240 bytes. The callback at RVA `0x2e418` is a 20-byte tail call to the
copy routine. Performance data is not independently proof of image quality.

Product-test module 1003 command 9 is a separate quality path. Its dispatcher
requires `0x5f4a8` bytes (390,312), exceeding the ordinary 4 KiB nested buffer.
The opt-in quality probe supplies a page-rounded 393,216-byte extent.
It performs its own sensor capture and raw processing, creates
and releases temporary template objects, and returns two metrics at offsets
36 and 40. Sensor selection is at offset 32; capture geometry is consumed near
the packet's end. Its callback at RVA `0x1f047c` is a four-byte branch to
`gf_algo_test_image_quality`; the preliminary sensor-test initializer selects
callbacks without issuing sensor commands. The probe uses sensor zero and
test variant zero.

On 2026-09-24, Chimera completed one illuminated quality capture with a finger
on the preview circle. All six commands and cleanup returned zero; calibrated
algorithm flags were one. The service ran for 959 ms. The returned metrics
were 45 and 100, with the suspected-fake flag zero. Illumination remained active
until the command returned, then switched off; app ownership, power and all
four GPIO owners returned to their baseline. No reboot was needed.

The two metrics are maxima across the two processed parts of the image, taken
independently from feature offsets `0x190` and `0x194`. The enrollment function
`gf_algo_do_enroll` at RVA `0x11e4fc` names those fields `image_quality` and
`valid_area` in its diagnostic strings. It compares them against runtime
configuration offsets `0x0c` and `0x10` respectively before registering a
feature. Thus this capture produced an image-quality score of 45 and a
valid-area score of 100. It proves nonzero feature processing, but not that
either image part passes actual enrollment. A later initialization-only run
returned minimum image quality 15 and minimum valid area 65, so both reported
maxima exceed their respective thresholds. Because the maxima are independent,
only an actual enrollment sample can establish acceptance. The suspected-fake
check is conditional in the firmware;
a zero flag alone does not prove liveness detection ran or is effective.

The six geometry words are touch X/Y, sensor X/Y, floating-point angle and
integer radius. The installed HAL supplies 540, 1910, 540, 1910, 84.0 and 127.
The mask code reduces the angle modulo 360 and squares the radius. The earlier
client comment incorrectly called 84.0 a radius; its packet bytes were correct.
The preview now uses radius 127 to match the actual mask. The first illuminated
capture used a smaller radius-84 preview, so it proves capture completion and
visible illumination, not full mask coverage or useful feature quality.

## Complete enrollment and matching contracts

The installed HAL confirms these core packets. Offsets refer to the nested
packet, which starts with the existing 28-byte common header.

| Module / command | Size | Operation and fields |
| --- | ---: | --- |
| 1000 / 1 | 40 | Begin authentication: group at 28, 64-bit operation ID at 32. |
| 1000 / 5 | 40 | Return the group's 64-bit authenticator ID at 32. |
| 1000 / 7 | 112 | Enumerate: count at 28, two ten-entry u32 arrays at 32 and 72. |
| 1000 / 8 | 28 | Cancel the current operation. |
| 1000 / 9 | 36 | Save the completed template: group at 28 and finger ID at 32. |
| 1001 / 2 | 176 | Delmar image matching; the generic dispatcher checks only 136 bytes. |

The larger 176-byte matching packet comes from the installed
HAL allocation and call, not the generic dispatcher's minimum. Client 0.11
adds an opt-in `match-sample USER_ID HANDLE_FILE` diagnostic. Version 0.11.1
passed an enrolled-finger match and rejected a different finger on Crystal.

The diagnostic reloads the group's templates and authenticator ID before
capturing one frame. Capture preparation uses stage zero and operation two,
as in `DelmarSensor::captureImage(2, 0)`, rather than enrollment's stage one
and operation one. Matching supplies one sensor, the first-capture flag, normal
authentication mode and monotonic microseconds. It leaves the algorithm's
configured matching threshold unchanged.

Each invocation chooses a nonzero random 64-bit operation ID. A successful
reply must name an enumerated fingerprint in the selected group and sensor
one, and contain the expected operation ID, secure user ID from the private
Gatekeeper handle, and reloaded authenticator ID. The packed token must have
version zero, fingerprint type two, a nonzero timestamp and a nonempty HMAC.
Token contents and the secure user ID are never printed. This checks token
structure and request binding, **not cryptographic HMAC validity**; output
explicitly reports `token_hmac_verified=0`. It is not a PAM authentication
backend. The signed-key verification boundary remains in the trusted
environment, as described by [AOSP authentication](https://source.android.com/docs/security/features/authentication).
The handle's packed layout follows [AOSP password_handle_t](https://android.googlesource.com/platform/system/gatekeeper/+/master/include/gatekeeper/password_handle.h).

One invocation performs at most one capture and matching command, then cancels
the authentication context and closes the app. No enrollment, template save,
or Gatekeeper credential operation is requested. Errors do not replay a scan;
illumination is released after capture even on failure. Host tests exercise
the actual ioctl path, empty and malformed inventories, malformed matching
responses, stale challenges, capture failures and cancellation failure.

Crystal's resident Gatekeeper returns the packed 58-byte handle with version
zero and its hardware-backed flag set. The first invocation rejected that
version before issuing a sensor command. Version 0.11.1 accepts supported
versions zero through two with the same layout. Its next invocation matched
the stored finger `1931346652` in group `2002000`, checked all token fields and
completed all 14 commands and cleanup in 892 ms. A different finger returned
1008 (`0x3f0`, no match). An uncovered-circle control returned 1014 (`0x3f6`),
which `gf_algo_do_authenticate` selects when image quality falls below the
runtime minimum. Both rejected runs cancelled and cleaned up normally, without
a match report. The control recorder had initially expected 1008; its receipt
retains that failed assertion and the subsequent decoded-status annotation.
These are separate fresh-app sessions using the saved enrollment, not an
in-memory enrollment result. Evidence is in
`oneplus8-fingerprint-crystal-match-runtime.json`. Desktop authentication and
cross-reboot state restoration are still unfinished.

`inventory USER_ID` starts the authentication context before enumeration and
the authenticator query, so the selected group's stored state is loaded. It
uses operation ID zero and sends no capture or matching command. The arrays
in the enumeration reply contain group IDs at 32 and finger IDs at 72, each
with room for ten u32 entries. Only entries marked as saved in G5's finger list
are returned. Counts and every returned identity must be checked before use.

The first live inventory passed all eleven commands and cleanup in 675 ms at
21:48 UTC on 2026-09-24, using client 0.9.0 from commit `5b9f9883`. It reported
zero templates and a nonzero authenticator ID. That ID alone therefore cannot
establish that any fingerprint is enrolled. The two private calibration files
were the only files before and after the test; no template appeared. The
test requested neither a frame nor illumination nor a Gatekeeper credential
operation. Both recovery flags stayed clear, all four GPIO owners returned to
baseline, and the normal boot, system and original single-sample client were
retained. The consumed receipt is
`oneplus8-fingerprint-inventory-runtime.json`, alongside host/native build and
staging evidence under the same inventory prefix. Reading an empty group does
not yet prove that a completed enrollment survives app reload or matches.

The Delmar matching callback at RVA `0x2da54` uses the sensor list at `0x88`,
the first-capture flag at `0x90`, and returns the matching sensor at `0x91`.
It passes group and finger outputs at `0x2c` and `0x30` to the matcher. An empty
sensor list can return success without processing an image, so a zero command
status alone cannot establish a match. Request construction and output
sentinels must exclude that false-positive path.

After successful image matching, event 5 calls the core handler at RVA
`0x11cf4`. It fills a 69-byte hardware authentication token at nested offset
`0x3c`: the requested operation ID, the matched finger's secure user ID, the
group's authenticator ID, and the trusted timestamp. The installed HAL sets
version zero and big-endian fingerprint authenticator type two before the
call. The handler calls the HMAC generator but does not propagate its error.
Consequently token fields and a newly written signature need independent
validation; command success must not imply a valid token. The callback's
timestamp conversion produces the token ABI's big-endian milliseconds.
Actual matched and nonmatched fingers, token freshness, and app reload still
need hardware qualification before any login integration.

Core save at RVA `0x106e8` finds the selected in-memory finger. For a new
template it generates a new authenticator ID, binds the enrollment's secure
user ID, writes `auth_token_GROUP.so`, then writes the template and a backup as
`finger_GROUP_SLOT.so` and `finger_GROUP_SLOT_bak.so`. SLOT is the internal
storage slot, not necessarily the returned finger ID. The authenticator-ID
serialization is nine bytes: marker `0xf5` followed by the ID. The main template
serializer includes tagged identity fields and a CRC32. These formats alone
do not establish encryption or tamper resistance; storage passes through the
selected `gxfile` backend. Keep the development state private and in RAM until
the complete persistence path has been qualified.

A successful save status does not prove every file is durable. In particular,
the firmware logs a failed backup write and can still return success. The
enumeration command also reconciles the in-memory list with stored files and
can restore the primary file from its backup. It must not be treated as a
strictly read-only inventory operation. Reload and matching checks are needed
before declaring a saved enrollment usable after restarting the app.

The enrollment-start callback at RVA `0xc168` allocates a new in-memory finger.
Cancel at `0xc3d4` releases that object. Callback `0xc574` handles event 17,
**post-authentication**; its embedded name is
`handle_auth_post_authenticate`. It is not an authentication-start callback.
Closing G5 after every frame cannot implement a complete multi-sample
enrollment. The session mode therefore keeps one application reference across
samples, preserves packet serial numbers, and sends save only after accepted
samples for the same finger reach zero remaining. Explicit cancellation,
deadline expiry and errors release the session without an automatic save.

Static exports with prefixes `oneplus8-fingerprint-g5-template-matching` and
`oneplus8-fingerprint-hal-template-matching` contain 25 functions / 4,874
instructions and eight functions / 629 instructions respectively. Both use
the same preserved installed firmware and HAL hashes as earlier qualification.
Their JSON receipts include filename strings and the HAL's literal command
headers. These are static findings; the multi-sample session, template save,
reload and matching have not yet been exercised on Chimera.

The additional `matching-response` exports contain ten G5 functions / 1,315
instructions and four installed HAL functions / 551 instructions. They cover
the matching callback, event handler, token generation, enumeration and
template-encoding wrapper. The encoding wrapper delegates to the vendor
algorithm; it does not by itself establish encrypted template storage.

## Evidence and next work

Flat project artifacts with prefix `oneplus8-fingerprint-g5-enrollment-policy-`
contain the reproducible analysis and Ghidra log; the corresponding `.decomp.c`
and `.disasm` files contain the exports. Disassembly is generated from verified
executable program segments and must contain every expected instruction.
The reconstructed ELF has no usable section disassembly through plain
`objdump -d`; file-format headers alone are not instruction evidence.

The first quality test is recorded in the flat artifact
`oneplus8-fingerprint-quality-runtime.json`; its `first` run is consumed.
Source, host/native tests and staged package identities are recorded alongside
it under the same quality prefix.

`oneplus8-fingerprint-enrollment-policy-runtime.json` records the successful
531 ms initialization-only policy query. Client 0.2.1 reads the existing
156-byte configuration at nested offset 28; it sends no new command to obtain
these fields. The build and runtime receipts share the enrollment prefix.
The read-only code qualification is `oneplus8-gatekeeper-source-audit.json`.
Exports with prefixes `oneplus8-gatekeeper-android-b-hal`,
`oneplus8-gatekeeper-android-b-deviceutils` and `oneplus8-gatekeeper-firmware`
record the selected functions and full instruction coverage. The firmware
export contains 34 functions and 3,145 instructions.

`oneplus8-gatekeeper-resident-runtime.json` records resident-name qualification
and the request without G5. `oneplus8-gatekeeper-recipient-runtime.json` records
the successful 152-byte response while G5 was loaded. The combined acceptance
test is `oneplus8-fingerprint-token-key-runtime.json`, built from commit
`95045e8b` as client 0.4.0. Its build receipt records native ARM output hashes.
These runtime transactions are consumed. The successful combined test released
all four GPIO owners, left both transport recovery flags clear, and retained
generation 43 on the same boot. No raw image, password, template or plaintext
signing key was exported. The earlier RAM-only wrapped-envelope file was
removed after combined acceptance.

`oneplus8-gatekeeper-namespace-audit.json` records the stock daemon extraction
and map removal. The namespace and storage-selection exports contain 15
functions / 1,545 instructions and three functions / 364 instructions,
respectively. `oneplus8-rpmb-counter-runtime.json` retains both the initial Unit
Attention and the successful counter read. The probe source includes host
checks for exact CDB and frame bytes, forbidden requests, malformed replies,
transport errors and no automatic retry. These tests and the live counter read
required no kernel replacement or reboot.

`oneplus8-rpmb-supplicant-runtime.json` records target discovery and registration.
`oneplus8-gatekeeper-credential-runtime.json` records the consumed enrollment and
verification transactions. `oneplus8-fingerprint-authorization-runtime.json`
records the ten-command G5 acceptance test from source `8e97ce8b`. The sample
build and staging receipts use prefix `oneplus8-fingerprint-sample-`, source
`52b6f3f8`. The first sample passed on Chimera at 22:48 UTC on September 24, 2026. All
13 commands and cleanup succeeded in a 1.143-second service run, with
`enrollment_sample_accepted=1`, 30 samples remaining and both part statuses zero.
The application closed without an explicit template save. Illumination returned
to zero and all four GPIO owners returned to baseline on the unchanged boot.
The consumed receipt is `oneplus8-fingerprint-sample-runtime.json`, run `first`.

Next qualify the prepared multi-sample session, private template persistence,
matching and fprintd/Phosh authentication.
Preserve Android enrollment and calibration throughout.


## Retaining progress after duplicate-area samples

The first retained session on Chimera accepted three samples, with remaining
counts 30, 28 and 26. The fourth capture completed, but enrollment processing
returned matching outer and nested status 1047 (`0x417`). The old client
cancelled and performed post-enrollment cleanup. No template was saved, the
private state files stayed unchanged, illumination returned to zero, and the
sensor power module released its GPIOs. The consumed evidence is
`oneplus8-fingerprint-session-runtime.json`.

In the installed firmware, `gf_algo_do_enroll` returns `0x417` after its
stitching check detects insufficient new area or excessive overlap. It calls
`eraseLastFinger` to discard the latest registration and leaves the active
object available. Strings at RVAs `0x395fd4` and `0x396080` identify the
increase-rate and overlap checks. This is distinct from a failed capture,
transport failure, or successful completion of enrollment.

The session client now reports this exact response as a request for another
placement. Only a completed TEE call with the expected algorithm command and
matching outer/nested `0x417` statuses can take that path. It does not mark the
sample accepted, trust its unwritten progress fields, or repeat the same packet.
A later explicit sample command captures a new image. Every attempt counts
toward the 96-attempt limit, and saving still requires a valid accepted sample
with zero remaining. Other errors retain their cancellation behavior.

Actual-client tests cover rejection before and between accepted samples,
retained application and authorization state, save refusal after rejection,
malformed statuses, wrong command identity, TEE failure and the attempt limit.
Client 0.10.0 then passed the retry behavior on Chimera: three samples were
accepted, and seven duplicate-area responses retained the same progress at 26
remaining. Explicit cancellation, post-enrollment and cleanup succeeded. No
file was added to the private state directory. The receipt is
`oneplus8-fingerprint-session-retry-runtime.json`.

The tenth attempt was an owner-confirmed uncovered-circle control, and it also
returned 1047. A subsequent quality capture after fresh app initialization,
again with the circle uncovered, returned image quality 42 and valid area 95.
The earlier finger-present factory result was 45 and 100. These controls do not
prove a stale frame, but they show that high quality/area scores and accepted
initial samples do not yet establish usable fingerprint discrimination. Do not
promote this milestone to successful enrollment or authentication.

The `fresh-capture` static exports show that `gf_bus_dc_get_hr_image` issues an
SPI read and copies its response into image buffers. `gf_algo_process_raw_data`
then invokes the algorithm's processing callback. That narrows the next
investigation to actual frame freshness, capture/illumination setup and useful
finger-dependent features. Verify the handset's stock Android fingerprint
baseline if it is unknown. Saved enrollment, reload and matching remain untested.

The quality control is run `uncovered` in
`oneplus8-fingerprint-quality-runtime.json`; both runs are consumed. The preview
controller now checks logind's `LockedHint` independently of ScreenSaver
`GetActive`, which describes display blanking in the deployed Phosh version.
The preview program exits after five minutes; a longer systemd limit does not
extend that application deadline.

## Enrollment quality and area retries

On September 25, 2026, Crystal's native GNOME enrollment accepted eight samples
with 17 parts remaining. A subsequent completed `enrollment-sample` command
returned matching outer and nested status 1014 (`0x3f6`). Capture preparation,
frame reading, cancellation, post-enrollment and shutdown all succeeded. The
client nevertheless converted the quality rejection into `-EREMOTEIO` and
aborted the session. The status-only trace is
`oneplus8-fingerprint-target-helper-status.log`. This retry used the installed
Settings package after the candidate app was closed, so it does not validate
the new optical target.

The preserved firmware's `gf_algo_do_enroll` checks feature quality against the
configured minimum and returns 1014 for an inadequate sample. It also returns
1013 for insufficient area. Version 0.12.1 treats these exact, matching statuses
from the expected enrollment command as requests for another placement. Earlier
progress and authorization remain active, but the rejected sample is not
accepted and cannot authorize saving. A new sample still performs fresh capture.
Mismatched headers, a TEE failure and all other command errors remain failures;
the 96-attempt bound and final valid-sample requirement remain unchanged.

Tests exercise rejection before and between accepted samples, eventual save,
refusal to save immediately after rejection, malformed/TEE responses and the
attempt limit. The libfprint backend now distinguishes a failed helper from
malformed successful output. The former is an ordinary operation error; calling
it a protocol error made fprintd report `enroll-disconnected`, causing GNOME to
forget its claim while the daemon still held it. Its native test retries on the
same open device after a failed enrollment.

## Single-template removal

Static stock HAL and G5 analysis identifies `gf_fpcore_remove` at RVA `0xeee0`.
The HAL `FingerprintCore::removeTemplates` at RVA `0x31f8c` uses core module
1000, command 6, with a 120-byte nested packet. Request group and finger IDs
are at offsets 28 and 32. The reply contains count at 36, up to ten finger IDs
at 40 and the corresponding group IDs at 80. The handler removes the primary
persistent object and its backup before updating the in-memory finger list.

Finger zero selects all templates; the Linux client never permits that value.
A missing identity can return success, so the client checks a full validated
inventory before removal and requires the subsequent inventory to retain every
other identity. It validates the exact removed finger/group acknowledgment,
queries the resulting authenticator and checks app shutdown before reporting
success. Crystal subsequently passed absence after a fresh app load and the
owner verified that the deleted spare finger cannot unlock, while retained
thumbs still unlock. The explicit Settings removal action also passed without
the earlier reenrollment/cancellation error. Secure object removal does not
promise forensic overwrite of the underlying flash.

Evidence: `oneplus8-fingerprint-g5-template-deletion.*` and
`oneplus8-fingerprint-hal-template-deletion.*` in the project artifacts.
The analyzed HAL SHA-256 is
`e69f9a3dc2883003170314c67620f999513d51dd42eccc3d0c545e05c6f8f0f7`.

## Result-token verification research

`auth-token.h` implements host-tested request framing for an ephemeral
HMAC-SHA256 key bound to the existing secure user ID and fingerprint type.
It omits both NO_AUTH_REQUIRED and AUTH_TIMEOUT. The trusted begin-operation
handle must become the G5 authentication challenge. Finishing an empty-message
sign operation with the returned HAT exercises Keymaster's authenticated-token
path; the HMAC signing output is only a completion check. The HAT/key blob and
signing output must remain in RAM and be wiped after cleanup.

The diagnostic `oneplus8-gatekeeper-client reject-invalid-token` uses this framing
through the checked TEE transport. Its disposable key uses test SID one; its
token has a matching operation challenge and type, but an all-zero MAC. It
requires authentication rejection, operation consumption and clean cleanup.
Host tests exercise real client code with mocked TEE replies, cancellation and
transport failures, including an errno equal to Keymaster's rejection code.
Neither the probe nor its host tests establish genuine HAT acceptance. Desktop
matching still reports `token_hmac_verified=0`.

The first hardware probe on Crystal returned -49 at key generation, before
Begin. Cleanup passed with unchanged enrollment metadata and no transport
quarantine. The firmware's `add_kmta_origin_tags` at RVA `0x5fcc` unconditionally
calls `get_current_time` at `0x1c8e8`, which maps a failed `time_getutcsec` to -49.
This matches the earlier missing-UTC generation failure on Chimera. The new
optional UTC listener supplies ordinary wall-clock metadata through the
existing provider; it does not change authentication policy or trusted time.
See [the listener documentation](../qsee-supplicant/UTC.md).

At 08:47 UTC on September 25, enabling that listener on Crystal changed the
probe from generation failure to successful generation and Begin, authentication
rejection (-26) and consumed-operation confirmation (-28), with clean cleanup.
The same probe binary was used. The provider logged a valid UTC callback.
Current enrollment metadata, boot ID and active system were unchanged; no
kernel replacement or reboot was needed. This proves synthetic-token rejection,
not acceptance of a real fingerprint token. The separate `verify-token-sample`
diagnostic now connects the G5 capture to the trusted operation handle and
supports genuine, altered-MAC, altered-identity and stale-operation tests.

The installed firmware's `verifyAuthorization`
handler does not verify an incoming HAT. Static exports instead establish
`validateUser` at RVA `0x1c9f4`, `user_auth_finish` at `0x1c994`, and the legacy
finish parser at `0x113ec`. Finish uses a 36-byte header and AUTH_TOKEN tag
`0x900003ea` carrying 69 bytes. Blob offsets are relative to the parameter array.
The handler checks the token HMAC over 37 bytes, the trusted operation handle,
secure identity and authenticator type. It destroys the operation even on
rejection; a subsequent abort must report invalid handle (-28).

Before integration, qualify the request framing and fail-closed behavior on
hardware, then demonstrate valid matching and rejection of altered MACs,
identities and stale challenges. Do not change the disk-unlock provider or its
keys for this experiment. Firmware exports are in
`oneplus8-keymaster-auth-operation.decomp.c`; policy semantics are documented by
[AOSP Keymaster 4.0](https://android.googlesource.com/platform/hardware/interfaces/+/refs/heads/main/keymaster/4.0/types.hal).

### Password-only boot initialization

Version 0.17.1 removes a dependency on automatic encrypted-root unlock. After
a password-only boot, the resident Keymaster app can be reachable but return
`KM_ERROR_KEYMASTER_NOT_CONFIGURED` (-64) to ephemeral key generation, before
any fingerprint scan. Only that completed response triggers the same legacy
`0x116` configuration used by `qseecom-key-release`: zero OS version, OS patch
level and vendor patch level for Linux. Generation is retried once. An already
configured app is left alone; transport errors and other trusted-app errors
remain failures. The fingerprint-bound HMAC policy and token proof are unchanged.

Packet tests cover the unconfigured path, reuse, configuration failure, repeated
-64, unrelated errors and uncertain transport completion. These tests do not
replace physical matching after a password-only boot.

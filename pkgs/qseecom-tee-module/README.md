# Checked QSEECOM TEE frontend

An opt-in external kernel module for the checked transport in
`../qseecom-app-lifecycle`. It creates standard TEE client and privileged
endpoints with implementation ID 5. Loading the module does not register
listeners, load a trusted app, power the fingerprint sensor, or touch storage.
No service or normal machine configuration enables this package.

The interface and cacheable shared-memory design follow
[wrobelda/linux qcom-qseecom-tee](https://github.com/wrobelda/linux/tree/662435b853d865d360507f5daee6ff309838c5ca/drivers/tee/qseecom),
including Dawid Wróbel's GPL-2.0-only driver. This adaptation uses checked SCM
operations and keeps ownership after uncertain completion. Image assembly
follows that branch's `qcom_mdt_read_image`, with bounded parsing for ELF32 and
ELF64; the installed OnePlus 8 `gfp9608` image is ELF64.

## Interface

Both endpoints initially require `CAP_SYS_ADMIN`. They do not claim
GlobalPlatform or registered-user-memory support. The reference
`qsee-supplicant` and `qsee-app-loader` use this ABI unchanged.

- Client open: zero UUID and one input memref containing a NUL-terminated
  application name. An existing app reference must have been established through
  the privileged endpoint first.
- Privileged open with a name: acquire an existing owned app or load
  `<name>.mdt` and its segments through `request_firmware`. Names contain only
  ASCII letters, digits, underscore or hyphen. Session allocation precedes load.
- With the opt-in, read-only module parameter `allow_keymaster=1`, privileged
  open of `keymaster` or `keymaster64` looks up that exact resident name and
  creates a Linux reference. Chimera's boot firmware provides `keymaster64`.
  It never loads firmware for that name, even if lookup fails. The default
  rejects this request. A zero app ID or collision with a different tracked app
  fails without changing either app. Ordinary client sessions can then share
  the reference through the existing name ABI.
- Privileged open with two parameters: value input containing a nonzero
  listener ID, then a page-sized/aligned memref in/out. The maximum buffer is
  1 MiB. Only one context owns the listener receiver; an independent loader
  context can coexist with it. Registration claims the receiver before daemon
  readiness, so app startup need not race its first receive ioctl.
- Invoke: function zero, request and response memrefs, then at most four
  `(offset/width value, nested memref in/out)` pairs. Width must be **4**.
  All commands use the checked modified-32-bit whitelist operation, including
  those with no nested references. Unsupported firmware features fail without
  a legacy fallback. Nested buffers must include all padding the TA accesses.
  Exact request/response aliases remain aliased in private TZ memory. This is
  required by G5, which writes its status into the request envelope.
- Receive: at least two empty parameters; returns a value input cookie and the
  listener's memref in/out. Every input memref reference is dropped, including
  on malformed input and error paths. Send: one value output echoing that cookie,
  with zero return status for success. Stale and duplicate replies fail.

Applications are referenced by sessions, not by a designated loader process.
The last session shuts down an app loaded by this frontend; it only frees the
Linux reference for resident Keymaster. Context locks serialize invoke and session
close; the device's app lock serializes app load, commands and shutdown across
contexts. Pointer references to live registry entries avoid ID-reuse races;
unexpected duplicate IDs quarantine the frontend instead of evicting an app.
Keymaster's lifetime remains owned by boot firmware. Other boot-owned apps are
outside this interface. The resident reference does not authorize loading,
reconfiguration or shutdown by a competing driver. Clients still need their
own protocol and storage validation before sending stateful commands.

## Ownership and recovery

Userspace maps ordinary cacheable pages; secure world sees only zeroed,
private TZ buffers. Request, response, whitelist and nested buffers have
separate extents. Image staging includes the stock loader's extra MDT extent
and room for physical 4 MiB alignment. Only terminal completion releases staging.

The read-only `load_buffer_size` module parameter optionally reserves image
staging at module startup. The shared OnePlus 8 configuration reserves 16 MiB,
covering G5's approximately 11 MiB staging request before desktop/Android
workloads can fragment contiguous DMA memory. The app mutex serializes reuse;
every completed or unsubmitted operation clears the entire reservation.
An unresolved operation detaches it into the existing retained-buffer list and
quarantines the frontend. It can never be borrowed again. Larger images use
independent bounded staging. Initialization failures and normal module exit free
the reservation; failure to allocate a requested reserve prevents startup.

This targets the October 16 failure on Crystal: app-load allocation returned
`ENOMEM` despite available ordinary RAM, before SCM submission, with quarantine
off. A kernel compaction attempt did not recover it. The first occurrence
preceded the terminal configuration switch. Regression tests reject new pool
allocations after startup and require repeated loads to succeed, while checking
zeroing, terminal failures, unresolved retention and startup-error cleanup.

Unknown load/send completion retains the allocations and pools. Failed shutdown
retains the application entry. Ambiguous registration or failed withdrawal
retains listener metadata, TZ memory, SHM, the owning context and callback code.
A permanent module pin prevents ordinary unload after uncertainty. The read-only
`/sys/module/qseecom_checked_tee/parameters/recovery_required` flag then becomes
true; recover through a normal reboot. Do not force-unload this module.

Failed checked operations log the fixed operation name, Linux error, completion
class, transport/listener status, secure-world result and response type. Image
staging allocation failures are labeled separately, before SCM submission.
Successful operations stay quiet. The diagnostic excludes application names,
IDs, opaque result data, addresses and request/response contents; it does not
change retention or authorize retrying an unresolved operation.

A callback waits at most ten seconds for userspace. A timeout disables the
listener **and its receiver context**. Reopening a session in that context cannot
reuse a buffer that an old worker may still write. Close the daemon context
before replacing it. The SCM layer separately bounds exchanges; its deadline
cannot interrupt a stalled SCM call.

The callback acquires only the supplicant mutex. Registration and withdrawal
never hold that mutex across SCM calls. Closing a context first wakes any
blocked callback with failure, then withdraws listeners. Successful explicit
listener close retains its output SHM reference until context close, because
TEE core serializes `supp_recv` output after the callback returns. This prevents
concurrent close from freeing that output memref. `close_context` breaks the
listener/SHM/context reference cycle; `release` alone cannot do so.

The module owns a root device, with no platform unbind path or device-managed
memory that could disappear while secure world still owns a registration.
Standard TEE open files and registered callbacks pin the module; uncertain
operations retain an additional permanent pin.

## Verification and limits

`python3 test.py` compiles the actual frontend with TEE/SCM ownership doubles
and UBSan. It covers listener registration errors, withdrawal, timeout and stale
replies, startup callbacks, reference ownership, app sharing and shutdown,
uncertain commands, parameter validation and malformed images. Deliberate
unsafe mutations must fail. These synchronous doubles do not prove real
scheduler interleavings or firmware behavior.

Failure-log tests exercise the production load, command, shutdown, listener
registration and withdrawal paths. An exact field allowlist rejects private
data in logs, while ownership assertions verify that diagnostics preserve the
quarantine. A staging allocation failure remains retryable without quarantine.

Resident-app checks cover disabled access, privileged establishment, shared
references, successful commands, last-close behavior, lookup/allocation errors,
zero IDs, ID collisions and uncertain completion. They require zero Keymaster
load/shutdown calls, including on context close. Deliberately shutting down a
resident app or bypassing the opt-in must fail the tests.

An optional firmware fixture check assembles the actual installed image and
compares its digest, using RAM scratch and without embedding proprietary
firmware in the package:

```
python3 test.py --firmware-archive ARCHIVE --expected-packed-sha256 DIGEST
```

The Nix module build uses the exact checked kernel, its full-build exports,
unchanged normalized configuration and persistent ccache. It must pass Kbuild,
MODPOST and every import's export check. A matching release string alone is
insufficient: old checked-transport probe modules have an incompatible outcome
structure.

On 2026-09-24, a monitored Chimera / OnePlus 8 diagnostic boot registered FS 10
and GPFS 0x7000 through this frontend. The signed G5 app read the isolated
factory calibration copies in full: 296,976 bytes in 15 reads and 68 bytes in
one read. Its algorithm initialization flag changed from 0 without the service
to 1 with these files, with processing dimensions 120 by 180. The copies were
unchanged. Owned app shutdown, listener withdrawal and both module unloads
completed with quarantine off. The syscall trace recorded counts, not payloads.

That first test used the checked kernel app API. A subsequent userspace test on
the same device loaded G5 through a privileged session, transferred ownership
to a standard client session, completed calibrated sensor/algorithm
initialization and an internal frame read, then closed the app and released
sensor power. Both client runs passed on one boot; only the small power module
was reloaded between them. Evidence is in `oneplus8-fingerprint-client-runtime.json`.
These results do not establish fingerprint image quality, enrollment, matching
or desktop authentication.
Evidence is in `oneplus8-fingerprint-calibration-bridge-{analysis,app-runtime,
filesystem-runtime}.json` under the project's private artifact directory.

Test with isolated private state seeded from preserved calibration copies;
never expose Android's persist or enrollment store to the daemon. A TA read
path may repair files. Stop app clients/loader before stopping the filesystem
daemon. Board power ownership, bounded panel illumination, a OnePlus G5
protocol profile, enrollment, matching and Phosh/PAM policy remain separate
work. This raw transport does not make an authentication claim or bypass
trusted-app authorization.

# Checked QSEE application lifecycle

This optional kernel extension supplies the missing signed application load and
shutdown operations, plus a checked modified-command transport, through the
existing SCM implementation and mutex. It has no boot-time caller, firmware
image or userspace device. Listener providers are registered explicitly through
the checked kernel API described below.
Stable Chimera and Crystal configurations do not select this kernel.

The OnePlus stock driver uses QSEE OS owner 50, application-manager service 1,
command 1 with three value arguments (MDT length, packed length, physical image
address), and command 2 with the owned app ID. Loading executes the signed app's
startup code. The caller must prepare the sensor and audit startup dependencies
before using this interface; a successful kernel build is not a live-load result.

The checked functions always initialize an explicit completion result:

| Completion | Caller responsibility |
| --- | --- |
| Not submitted | No application buffer was submitted; release staging memory. A value-only feature query may have occurred. |
| Completed | A recognized terminal result was received; release request memory. A failed shutdown still leaves the app owned by the caller. |
| Unresolved | Retain request memory, its TZ pool and app resources until reboot. Further QSEECOM calls are rejected before entering SCM. |

Transport errors, unfinished/listener-blocked replies, unknown result values and
malformed successful load replies are unresolved. The quarantine has no runtime
reset operation. A root-readable parameter reports that recovery is required.
Existing lookup/send behavior remains unchanged until a checked request triggers
quarantine. All paths share the actual existing call lock.

Input validation rejects null/empty/overflowing image ranges, lengths exceeding
the stock 32-bit fields, unaligned physical starts, and endpoints that are not
contiguous TZ memory. The checked extent is `mdt_size + image_size`; the caller
must own and initialize that entire range and zero its extra staging bytes.
The wire `image_size` remains the complete packed image length. Endpoint
checks do not establish ownership of arbitrary kernel pointers. The app ID must
belong to a load performed by the caller, with other users quiesced before unload.

The host harness compiles the actual extension and the patched kernel's actual
low-level call function. It injects terminal and unfinished responses, malformed
IDs, transport errors and invalid ranges, then checks barriers, lock ownership,
the full descriptor, output initialization and rejection of subsequent calls.
Undefined-behavior checks are enabled. An intentionally broken completion state
must fail the suite. This verifies the API contract; secure-world behavior and
the eventual caller's retained-resource lifecycle still need hardware tests.

The userspace listener bridge and full fingerprint protocol remain work in
progress. The
modified-command transport below has host coverage and a manual hardware
caller; its first application-level rejection is recorded below.
This extension does not implement enrollment or unlock by itself.

## Checked listener callbacks

The optional registration API follows the stock legacy listener ABI: QSEE OS
owner 50, service 2, commands 1 (register), 2 (withdraw) and 3 (respond).
Registration takes an ID, an RW TZ buffer address and its length. The stock
Android driver also tries a separate smcinvoke registration command first;
this extension uses the legacy command, as does the referenced Linux QSEECOM
TEE driver. Hardware support for this registration path remains to be tested.

Up to sixteen providers may own disjoint registered buffers. Registration pins
the callback's module before entering SCM. Only successful withdrawal releases
that pin and permits freeing a registered buffer. Ambiguous registration also
retains the provider and its memory until reboot; terminal registration failure
releases the temporary pin. The provider owns its metadata, context and pool.

Checked load, shutdown and modified-command calls can now service callbacks
for registered IDs while holding the same global SCM mutex. Each reply is
preceded by a write barrier; each returned request has a read barrier before
dispatch. A provider must bound its userspace wait to ten seconds and never
reenter QSEECOM. Only a zero provider result sends wire success. Unknown IDs,
malformed requests, transport errors, an unfinished exchange after 256 callbacks,
or an elapsed 30-second dispatch deadline quarantine the interface and retain
all ownership. The deadline is checked between callbacks; it cannot interrupt
a stalled SCM call or a provider that violates its bounded-wait contract.
Raw SCM status and listener dispatch status have separate outcome fields.
The outcome structure changed, so rebuild every diagnostic caller against this
kernel. Old probe modules are not ABI-compatible even if `uname -r` matches.

Registration and withdrawal do not themselves dispatch callbacks: an unexpected
nonterminal result keeps their resources instead. Existing in-kernel lookup/send
APIs are not converted into checked lifecycle calls by this change. The future
TEE bridge must use the checked API for every new app invocation.

The host tests execute the actual implementation, including repeated FS and
GPFS requests during load, callbacks during modified sends, malformed/unknown
IDs, provider errors, transport failures, both bounds and clock wraparound.
They verify descriptor bytes, locks, barriers, ownership and module pins.
Mutations that free an unresolved registration, release a failed withdrawal,
or acknowledge a failed provider as successful must fail. These are host checks;
neither registration nor calibration delivery is yet proved on the phone.

The first Chimera G5 load trial on 2026-09-23 returned transport `-EINVAL`,
response `0xffffffffffffffd1`, and zero response type/data. No app ID was
established. This was not a recognized listener request. The caller retained
its allocation, sensor state
and module reference, and the SCM quarantine activated. Normal-image reboot
recovered display, touch and cellular IPv4/IPv6. The observed response is now a
host regression case. This proves the failure-containment path on hardware,
not successful application loading or fingerprint authentication.

Subsequent offline analysis of the byte-matched `tz_a` image
(`78ff19b4926cffbb3bc5e91b543935cefd356b4b91cf41feb62acf35d18d76b5`)
maps start command `0x32000101` to handler `0x1c0daa30`. That handler checks
the sum of its first two arguments before application creation, and returns
`-47` when its memory-range predicate rejects the result. The previous private
pool reserved 7,028,736 bytes; the firmware checks 7,032,408 bytes. Android's
driver also passes the complete packed length, so changing that field would
depart from the stock contract. This patch instead reserves the full extent
and checks its endpoint before SCM.

A corrected Chimera trial on 2026-09-23 then completed both load and owned
shutdown: transport and result were zero, the load returned response type
`0xee01` with app ID 4, and no quarantine was needed. The caller restored its
board state, released the complete allocation and unloaded normally. The signed
image and wire lengths were unchanged; this confirms the staging extent was
the cause of the earlier load rejection. This proves one startup/shutdown
sequence, not the fingerprint command protocol, enrollment or authentication.

## Checked modified-command transport

`qcom_scm_qseecom_app_send_mod32_checked()` handles the contiguous-buffer subset
of the stock modified-32-bit ABI. It patches up to four request pointer fields
and builds the exact 32-byte whitelist table in caller-owned TZ memory. The
whole nested range must stay below 4 GiB, even when the application is ELF64.
The request and response may exactly alias, as the installed G5 HAL requires.
All other shared extents, and all pointer fields, must be disjoint. This is a
checked kernel API, not a user-controlled physical-address interface. As with
load, mapping checks do not prove ownership of arbitrary kernel pointers.

Before mutating the payload, it validates every range and queries stock
whitelist feature 15. Version 1.0.0 or newer is required; encoded negative
errors are rejected. Query, pointer/table preparation and application submission
share one continuous QSEECom lock interval. Unsupported firmware is rejected
without silently switching to the legacy send command. A separate read-only
`qcom_scm_qseecom_whitelist_version()` supports capability preflight.

Unresolved command completion quarantines the transport. The caller must retain
all outer, response, whitelist and nested allocations and application resources
until reboot. There are no guessed listener acknowledgments. SCM completion
only establishes the buffer-lifetime boundary; application status and biometric
authentication require their own checks. Caller metadata and buffers must stay
stable, initialized, exclusively owned and alive throughout the operation.

The host suite runs the actual implementation with the real kernel argument
encoding macros. It compares a literal stock two-buffer packet/whitelist fixture,
checks the complete SCM descriptor and lock interval, rejects overlap, pointer
truncation, unmapped/overflowing extents, invalid capability replies and stale
whitelist bytes, and exercises terminal and unresolved replies. Address-limit
and whitelist-zeroing mutations must fail. The native kernel build and a first G5 command trial passed the transport
boundary: feature version `0x401000`, command completion and owned shutdown
with zero SCM status. The app returned outer status `0x3f4` before nested
dispatch, then a caller-only correction separating the nested page and whitelisting
its complete extent cleared that error. Preparation now succeeds; detection
returns the app’s SPI transfer error `0x401`. Sensor identification remains
unproven. See the app-probe README for exact tested module identities.

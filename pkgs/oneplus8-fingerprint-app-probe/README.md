# OnePlus 8 G5 app lifecycle diagnostic

This manually loaded module connects the proven OnePlus 8 board sequence to the
opt-in checked QSEE application lifecycle API. It is not in either phone's
normal system and does not implement enrollment, matching or Phosh unlock.

The module requires `run=1`; `detect=1` additionally enables the bounded
sensor detection sequence described below. `initialize=1` additionally selects
the initialization command; it requires `detect=1`. `algorithm=1` adds algorithm
initialization after sensor initialization and requires `initialize=1`.
`capture=1` adds a single
frame read inside the app and requires `initialize=1`. It checks the stock-biased
G5 strap, refuses an
already loaded gfp9608 app, and accepts only the exact 7,024,944-byte packed
installed Android B image with SHA-256
e0a5ff514662119df8a7d6e6e27c851edf3c7d2fcdef7aaba53cf3780e0f5fe7.
The offline firmware inspector prepares MDT plus numbered segments; the module
uses MDT length 7,464. No proprietary image is shipped in this package.

The staging allocation owns and initializes **7,032,408 bytes**, rounded to
7,032,832 bytes for its private TZ pool. The installed firmware validates the
sum of the two wire lengths, although the packed image already includes its
MDT. The extra 7,464 bytes are zero padding; the signed image and both wire
lengths are unchanged. Cleanup wipes the complete staging allocation.

It allocates a private coherent TZ pool, powers and resets the sensor using the
shared board helper, attempts one signed-app load, and immediately requests
shutdown of the app it loaded. Loading runs trusted application startup, which
may access the sensor. With the default `detect=0`, no application commands
are sent. The module registers no filesystem listener and selects no Keymaster,
product-test or template operations. The checked transport can dispatch requests
to a separately registered listener provider; any such provider needs isolated
storage before this module runs. Frame acquisition is opt-in and exports no image.
There are no implicit retries or runtime services.

The diagnostic reports SCM transport and listener dispatch errors separately.
Rebuild it against the checked-listener kernel: its expanded outcome structure
is not ABI-compatible with the earlier diagnostic kernel or probe modules.

On a completed load rejection, or a successful owned shutdown, staging memory
is released and the board is restored. An unresolved load, any failed shutdown,
or failed board restoration pins the module and preserves the resources still
owned by it until reboot. A terminal shutdown rejection still means a live app.
Never force-unload the module or reclaim a retained pool. The checked kernel
transport separately quarantines further QSEECOM calls on unresolved requests.
A kernel/secure-world stall cannot be bounded by a userspace command timeout;
recovery must be prepared before inserting this module.

The board helper is also used by the original strap/power diagnostic. Its pin
numbers, stock bias mappings, power/reset delays, IRQ storm guard and restoration
sequence are shared, not copied into a second implementation.

Before a physical trial, verify exact booted kernel/config/module identity,
normal boot recovery and owner availability, no fingerprint users, adequate
battery, and debugfs showing GPIO 23/68/77/125 as unclaimed GPIO inputs with
pull-down and 2 mA drive. Stage the packed image only in RAM under a scoped
firmware search directory and restore the previous search path after the call.
Capture metadata rather than private buffers. The first trial returned an
unresolved error and recovered through a normal-image reboot. Offline analysis
then identified the insufficient staging extent. The corrected allocation
passed a Chimera hardware trial on 2026-09-23: load and owned shutdown both
returned success, the GPIO states were restored, quarantine remained off and
the module unloaded cleanly. Exact tested module SHA-256:
`0a583f93af1fb8aa4c76ac6f80861f7ecdd25eb1770684ccdeec2659b4cb9f2b`.
This established one signed-app lifecycle. The later command trial below
reached an application rejection; capture, enrollment and authentication remain
untested.

The host harness compiles the actual caller with ownership-checking doubles.
Twenty cases cover board/setup failures, wrong strap, pre-existing app, bad
firmware size/digest, allocation and power failures, terminal and unresolved
loads, all failed-shutdown completion states, successful cleanup and failed
board restoration. Releasing resources after failed shutdown is deliberately
mutated and must fail. The load double also checks that the complete firmware
extent is owned, that extra bytes are zero, and that wire lengths and image
contents are preserved. These tests do not simulate TrustZone, the GPIO hardware,
or the cryptographic implementation. Native Kbuild and physical trials remain
separate checks.

## Optional sensor detection

With `run=1 detect=1`, the module first checks whitelist capability, then owns
two extra zeroed TZ pages: the first holds a 64-byte aliased request/response
and the 32-byte whitelist at offset 64; the second holds the nested command.
The complete second page is whitelisted, matching the separate page-backed
DMA buffer supplied by the stock driver. Logical packet lengths are 32, 28 and 44 bytes. This layout passed the shared-buffer preparation boundary on hardware. All extents
remain owned until the app shuts down. The transport independently checks the
complete physical ranges, including the stock nested 4 GiB limit.

After loading, it sends module 1002 command 9 with a 32-byte payload to wake
and open the secure SPI bus, then command 0 with 28 bytes for preparation and
command 1 with 44 bytes for detection. Each step runs only after the previous
step succeeds. This ordering comes from the installed G5 HAL's
`HalContext::init`: `Sensor::doWakeup` precedes `SensorDetector::init` and
`SensorDetector::detectSensor`. The exact HAL's constant at ELF VA `0x1a450`
is module 1002, command 9; `doWakeup` sends 32 zero-initialized bytes. There are no caller retries. The firmware may
retry SPI reads and apply its built-in register configuration when a chip read
fails. Detection is therefore not described as a purely read-only operation.
It does not deliberately request calibration, capture, enrollment, authentication
or template storage. The separate calibration callback is outside this path.

Log and DSP sharing are disabled. Both response status fields start with
sentinels; transport success alone is insufficient. The module validates those
statuses, the echoed module and command fields, and the exact firmware's
sensor-class/dimension result. A valid result sets `detected=1` and exposes only
type, class and dimensions, without dumping shared buffers. The chip words are
classified inside the TA; the returned class is not a raw chip ID.

On an unresolved command, all command memory, staging memory, app ownership,
board state and the module reference remain held until reboot. A completed
application rejection proceeds to owned shutdown, preserving the command error
as the final result. Any failed shutdown also retains all resources.

The host suite adds 26 cases for the exact packet layout, three-command ordering,
allocation and capability failures, rejection before submission, terminal and
unresolved completion at each command, malformed/unwritten replies, invalid
class/dimensions, and shutdown failure after detection. A mutation that permits
shutdown after an unresolved command must fail. The hardware detection result
is recorded below.

## First command trial and page-layout follow-up

The 2026-09-23 Chimera trial completed load, the modified command transport and
owned shutdown with zero SCM transport/result statuses. Whitelist feature 15
reported `0x401000`. The application rejected command 0 with outer status
`0x3f4`, leaving the nested status sentinel untouched. The caller therefore
stopped before detection, released the image after successful shutdown, restored
the pins and left quarantine off. Automatic normal-image recovery passed
cellular IPv4/IPv6 and the owner's display/touch check. Tested module SHA-256:
`d0addaea81cf107ff2c2c4bb74ba5d685b13dd6d6129c6f2364c628c3771e180`.

Static analysis of this signed application's entry maps the observed reply to
nested shared-buffer registration or preparation failure before dispatch. Its
common library uses singleton UID `0x17`, operation 0 to register and operation
3 to prepare for secure read. The outer status alone cannot distinguish these
two failures.

The first probe put the nested buffer 128 bytes after the outer request and
whitelisted only 64 bytes. Stock Android allocates a distinct ION buffer and
whitelists its scatter-gather extent. The follow-up separates the nested page
and whitelists that full owned, zeroed page. The hardware comparison below confirms that this combined layout correction
resolves `0x3f4`; it does not distinguish page separation from full-page
whitelisting as the individually necessary part. No transport,
firmware, command ID or logical payload length changes. Cleanup and unresolved
completion retention cover both pages. The observed outer rejection now returns
`-EREMOTEIO` without requiring the never-dispatched nested reply to be written;
an untouched outer status still returns `-EPROTO`.


On the next Chimera trial, module SHA-256
`46d1ed99d597845924d2a1390cc617467bf0d26de956b515555e2aa4a18e00a7`
returned outer/nested status 0 for preparation. Detection then reached the
sensor command and returned `0x401` in both statuses. The signed firmware's SPI
transfer wrappers use this error when a transfer fails. Thus the shared-buffer
boundary is working, while physical identification remains unproven. The next
investigation is stock SPI initialization and controller ownership, not another
packet-layout guess. The signed app, kernel and boot image were unchanged.

Owned shutdown succeeded, both command pages and image were released, GPIOs
were restored and quarantine stayed off. The automatic normal-image reboot
passed cellular IPv4/IPv6, service health and the owner's display/touch check.
Temporary target trial files/timers/roots were removed. A regression reproduces
successful preparation followed by both `0x401` statuses and requires clean
shutdown without reporting detection success.

## Wake before detection

The SPI-error probe omitted the stock HAL's preceding wake command. In the
installed signed G5 app, command 9 dispatches through `gf_sensor_wakeup`
(ELF VA `0x14eb0`), sensor callback `0x190b8`, hardware callback `0x1ab1c`
and Delmar T callback `0x25a34`. That callback calls `gf_spi_open` before a
sensor status-register read at `0x2186`. The configured controller is 14.
Preparation is a no-op for this board, and detection's SPI transfer wrappers
do not open the bus themselves.

The diagnostic now matches the stock wake/preparation/detection ordering.
It keeps the proven page layout, signed firmware, checked transport and owned
shutdown unchanged. A wake failure stops the sequence; unresolved completion
retains every resource until reboot, as at either later step. The host tests
first rejected the old sequence, then passed all 46 lifecycle/protocol cases
with the correction and rejected all three unsafe cleanup mutations.
The hardware result below confirms this correction.

The wake callback can also apply the firmware's register configuration when
its internal sensor-state flag is set. It is not claimed to be read-only.
It does not select the separate calibration, capture or template operations.
A fresh diagnostic boot and normal-image recovery remain required; no persistent
fingerprint service is installed by this package.

## Sensor detection succeeds on Chimera

On 2026-09-24, module SHA-256
`a6565af6c2a89ff46fa61baf768e507ed3a3933e84936cb91ae6b92024b4caaf`
from commit `7a869e26` passed the complete wake/preparation/detection sequence.
All three commands returned zero in the transport, outer and nested statuses.
The trusted app returned type 3, sensor class 0 and dimensions 182 by 132.
This is a hardware identification result, not a raw chip-ID dump or a
fingerprint capture. Adding the stock wake step resolved the earlier SPI
transfer error with the signed firmware, page layout and kernel unchanged.

Owned shutdown succeeded, allocations were released, GPIOs were restored,
quarantine remained off, and the module unloaded cleanly. Temporary firmware
was removed. Automatic recovery returned the normal kernel and generation 38;
cellular IPv4/IPv6 and service health passed. Enrollment and Phosh unlock are
still unimplemented.

The initialization diagnostic below follows the installed Delmar HAL's
272-byte command 2 payload and the traced calibration-storage boundary.


## Optional initialization diagnostic

`run=1 detect=1 initialize=1` adds one module 1002 command 2 after successful,
validated detection. It accepts only the physically verified class 0 for this
next step. The exact installed Delmar HAL uses 272 bytes, not the dispatcher's
84-byte generic minimum. Its input is zeroed, with the stock value 1 at offset
268. No calibration file or captured fingerprint is supplied by this caller.
The first three commands and the default lifecycle/detection modes are unchanged.

The TA copies the stock field to `g_sensor_data + 204`. It suppresses
`gf_store_put`; `gf_store_commit` also returns early when its file-store object
exists. **This field does not make initialization read-only.**
`gf_store_load_buffer` can load a valid `_bak` file and save it over a missing
or invalid primary file, without consulting the field. Initialization requests
calibration store type 1 and further tuning types 2 and 9. The default file
prefix is `/mnt/vendor/persist/data/`; names include `gf_persist.so`,
`gf_persist_unlock.so`, `gf_preprocess.so` and `gf_preprocess_unlock.so`, plus
backup names. The regular backend is FTS (mode 2), with fallback through the
normal file APIs (mode 0). The common library's `open` uses listener ID 10.

A nonzero configuration byte at 0x77 can create an RPMB store; its open helper
can add a partition. The traced zero-filled sensor configuration and initializer
leave that byte zero on this fixed startup path. That is static path evidence,
not a runtime claim about every possible command. No RPMB service or filesystem
listener may be introduced as part of this diagnostic. Keep Android persistence
unmounted and do not expose its files to firmware. An unresolved service request
must retain resources and recover through reboot; never acknowledge an unknown
callback as successful. A future storage bridge needs a separate review and an
explicitly isolated namespace before it can serve real files or writes.

Sensor calibration itself reads 64 bytes through 32 register reads and applies
one value to register 0x120. Later initialization allocates image buffers and
sets sensor parameters. No image acquisition, enrollment, matching or template
operation is selected here. The response must report one direct-chip sensor
(type 2), a 64-byte calibration result, the preserved input flag and a disabled
RPMB configuration byte before `initialized=1` is set. The calibration bytes
and sensor identifiers are never logged or exported; both shared pages are
wiped after owned shutdown. These checks do not retroactively prevent firmware
side effects and are not a substitute for the storage boundary above.

The host suite passes 20 lifecycle, 26 detection and 26 initialization cases.
It rejects malformed/missing metadata, every earlier command failure, an
unsupported detected class, uncertain completion and unsafe cleanup. Four
mutations are rejected, including omission of the stock initialization field.
The initial new-mode assertion failed before implementation. Native compilation
and a monitored physical initialization trial remain separate checks.

Static evidence is in the flat project artifacts: `oneplus8-fingerprint-init-contract`
(JSON, disassembly and reproduction script), the 44-function G5 calibration-store
export and the seven-function common-library storage-service export. These use
the exact preserved G5/HAL and installed common-library hashes. This probe is
still manual and absent from both production configurations.


## Initialization succeeds on Chimera

On 2026-09-24, commit `462fd1ca` and module SHA-256
`5ba0be07bae37b6b36998bdfa257f3f4cae76b2ef401e23ee64e2170ad97cf7e`
passed one physical wake → prepare → detect → initialize sequence. All four
commands returned completed transport and zero outer/nested statuses. Detection
reported type 3, class 0, 182 by 132; initialization separately validated its
expected type 2, one sensor, 64-byte calibration result, retained input flag and
disabled RPMB configuration byte. Both `detected` and `initialized` were true.
No calibration bytes or unique sensor identifiers were exported.

The mandatory preflight verified that Android persistence was unmounted, its
stock path was absent, and no legacy QSEE device or daemon was present. No
listener responses were supplied. Initialization therefore completes under
these conditions; this does not establish which optional file reads or fallback
paths ran internally, nor prove the quality of a captured fingerprint.

Owned shutdown and module unload succeeded, resources were released, GPIOs
were restored, quarantine remained off, and RAM firmware staging was removed.
Automatic recovery returned the normal kernel and generation 38 with the full
normal boot-image digest verified, working cellular IPv4/IPv6 and no failed
services. Temporary trial files, units and timers were removed. See
`oneplus8-fingerprint-init-{app-runtime,recovery-health,cleanup}.json` in the
flat artifacts directory for the attributed observations. The probe remains
manual and absent from both normal phone configurations.

Capture, enrollment, matching and desktop integration remain unfinished.
The next step is the stock capture/interrupt sequence and its display
illumination requirements, followed by a bounded capture test. Generic sensor
command 3 selects three callbacks in sequence. The installed Delmar HAL sends
56 bytes, while the dispatcher accepts a 40-byte minimum. The callback reads
fields at offsets 28, 32, 40 and 48. Complete the buffer-ownership, hardware
callback and display audit before extending the hardware probe.


## Optional frame read

`run=1 detect=1 initialize=1 capture=1` adds stock sensor module 1002 command 3
(56 bytes), followed once by command 101 (80 bytes). Missing prerequisites fail
before board access. Initialization must validate the single supported sensor
and its storage flag before these commands run. Every earlier failure stops
the sequence. Existing lifecycle, detection and initialization modes retain
their behavior.

The exact installed HAL's enrollment path calls `captureImage(1, 0)`; Delmar
forces the first packet field to 1, sets mode 1 and carries the packed sensor
selection at offset 40. This is an ID list, not an image-buffer address: its
`setSensorIds` implementation packs selection bytes into the sensor object.
The diagnostic selects only sensor ID 1 after initialization reports one sensor.
Command 3 prepares acquisition; it does not by itself prove an image was read.
The selected T callback can change sensor registers for retry configuration.

The stock follow-up reads each selected sensor through `readImage(0, id)`.
For the OnePlus 8's 1080-wide display, its 80-byte packet carries sensor ID 1 at
offset 32, zero area flags, coordinates (540, 1910) twice at offsets 44–56,
float bits `0x42a80000` (84) at 60 and 127 at 64. Remaining fields are zero.
The different 720/2550 defaults for another display are not used. These values
come from the exact installed HAL, including the customized coordinate setter.
No external image pointer is supplied by either command.

The TA owns the raw and processed image buffers. Command 101 resets frame
state, reads the sensor, checks data integrity, processes the image and updates
its mask/coordinates. Its internal read path retries CRC errors up to five
times. The caller issues each command only once, logs completion/status metadata
and sets `frame_read=1` only after command 101 completes successfully. No image
bytes or templates leave the app. **This flag establishes command completion,
not image quality or a usable fingerprint.** Illumination and finger placement
require separate verification; this diagnostic does not change the display.

The traced image path may save moiré tuning through `gf_store_put` and
`gf_store_commit`. The same initialization flag suppresses those operations;
the mandatory trial storage boundary still forbids an Android persistence
mount, QSEE filesystem daemon/device or listener replies. This is not a generic
read-only firmware API. Keep the fresh-boot, owned-shutdown and normal-recovery
requirements. An unresolved capture/read command or failed shutdown retains all
resources until reboot, as in the earlier modes.

The actual-caller suite adds 39 cases for prerequisite rejection, exact packet
bytes and ordering, earlier/new command failures, malformed/unwritten replies,
unresolved completion and all failed-shutdown states after acquisition. A fifth
mutation substitutes command 102 (mask calculation) for 101 and must fail.
The complete suite has 111 cases. Native Kbuild and a hardware trial remain
separate checks. Offline evidence: `oneplus8-fingerprint-hal-capture` exports,
disassembly and manifest, and the G5 `capture-entry` exports in the flat artifacts
directory. The normal system and Crystal do not load this diagnostic.

### First internal frame-read result

On 2026-09-24 at 14:30 UTC, Chimera boot
`20d2ea5c-27e0-4abc-9fba-92ab3b0bc1c6` completed module 1002 commands
9, 0, 1, 2, 3 and 101 with completed transport and zero outer/nested statuses.
The tested source is `ef7917a9`; module SHA-256 is
`ab82dff9352de0f725b6d09afa822ec9e7afb46e9f26da536f8febb1a1e6ef45`.
The caller reported `detected=Y`, `initialized=Y` and `frame_read=Y`.
Owned shutdown succeeded, command/image allocations were released, GPIO state
was restored, the module unloaded and quarantine remained off. Temporary RAM
firmware was removed. No image or calibration bytes were exported, no template
operations ran, and the trial did not change display illumination.

This establishes one internal frame-read command, not fingerprint image quality,
enrollment or unlocking. Next, trace the installed HAL's illumination and image
quality path before a controlled finger-placement test.

Automatic recovery returned normal kernel/generation 38 on boot
`210022a4-e4fc-4911-97d1-1ef70d39a0fb`. The complete normal boot-image digest,
cellular IPv4/IPv6, Phosh and ModemManager checks passed, with no failed services.
Temporary units, timers, trial roots and image copies were removed. Evidence:
`oneplus8-fingerprint-capture-{app-runtime,recovery-health,cleanup}.json`
in the flat artifacts directory. Crystal and Android B were unchanged.

Jean requested that routine display/touch questions stop for trials that do not
change those components. Automated service, cellular and recovery checks still
apply; a fresh physical check is appropriate when changing the panel/touch path
or investigating a concrete regression.

## Optional algorithm initialization

`run=1 detect=1 initialize=1 algorithm=1` adds module 1001 command 0 with
exactly 40 zero-initialized payload bytes, after the sensor's module 1002
initialization. An optional `capture=1` then runs the existing frame-read pair.
The algorithm command has its own module echo check; command 0 must not be
confused with sensor preparation. Only a completed command with zero outer and
nested statuses, flags limited to bit 0, and the installed app's 120 by 180
processing dimensions sets `algorithm_initialized=1`. These dimensions differ
from the raw sensor's 182 by 132. Flags and dimensions are metadata, not a
quality score. Unknown replies stop the sequence and follow the existing
owned-shutdown or unresolved-completion recovery path.

The packet comes from the preserved Android B G5 HAL, SHA-256
`e69f9a3dc2883003170314c67620f999513d51dd42eccc3d0c545e05c6f8f0f7`:
`DelmarAlgo::init` at ELF VA `0x2dca8` uses the module/command constant at
`0x1a560`. The signed application's `gf_algo_init` at `0xa68c` creates a
private finger list and calls the Delmar initializer at `0x2cb14`. That path
allocates processing memory and invokes calibration loading. It can fall back
to built-in KB defaults, so successful initialization does not prove factory
calibration, useful images, enrollment, matching, or secure unlock.

Calibration loading reaches `gf_store_get` through hardware callback `0x1ac74`;
its file-store read path can repair a backup if one is available. The probe
continues to expose no Android persistence, filesystem listener, or template
operations. Do not describe the complete trusted-app path as read-only.
The stock custom algorithm command 20 is deliberately excluded: its fallback
can copy persistent objects. An actual enrollment path needs a separately
understood storage and authentication contract.

The host suite covers the additional packet, both combinations with frame read,
invalid prerequisites, every command's terminal/unsubmitted/unresolved failure,
malformed algorithm metadata and echoes, and failed shutdown. It rejects a
mutation that sends the algorithm request to the sensor module. These tests
exercise caller ownership and protocol handling, not proprietary algorithm
behavior. Hardware acceptance remains separate.

## Algorithm initialization succeeds on Chimera

At 15:08 UTC on 2026-09-24, source `f8dfb662` and module SHA-256
`ec8c0d027ce20083844e03373e35ec59446f9e46657010cbb001e7b6b5d52ebb`
passed one algorithm-initialization trial. Sensor commands 9, 0, 1 and 2 and
algorithm module 1001 command 0 all returned completed transport with zero
outer and nested statuses. The algorithm returned flags 0 and dimensions
120 by 180. No explicit frame-read or enrollment command was sent.

Owned shutdown, buffer release, board restoration and module unload succeeded;
quarantine stayed off and RAM firmware staging was removed. The zero flag is
consistent with the traced calibration fallback, so this result establishes
processing initialization without proving factory calibration, useful images,
enrollment or matching. Those remain required before Phosh unlock integration.

The automatic return to normal generation 38 passed the complete boot-image
hash, cellular IPv4/IPv6 and service-health checks. Temporary trial units,
timers, GC roots and image copies were removed. Crystal and Android B were
unchanged. Automated checks were used without another routine display/touch
question, following Jean's preference for unchanged components.

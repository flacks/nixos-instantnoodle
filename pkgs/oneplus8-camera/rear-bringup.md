# OnePlus 8 main rear camera

This work targets the OnePlus 8 / `oneplus,instantnoodle`, not the 8T or 8 Pro.
The accepted IMX471 front camera remains available. Rear identification and
streaming use mutually exclusive options:
`mobile.oneplus8.camera.rearProbe.enable` and
`mobile.oneplus8.camera.rearStream.enable`. The shared Chimera and Crystal
camera profiles select streaming; the identification output explicitly
disables it. Crystal's profile also retains its fingerprint-enabled desktop.

## Current deployment, 2026-09-27

Both phones retain the shared rear-camera configuration and the same Camera
and libcamera packages through commit `de230534`. Chimera was updated without
rebooting; Crystal booted the reviewed rear-camera device tree. Both selected
generations are active, with no failed system or user services. Crystal's
fingerprint records are unchanged.

The automated video-to-photo transition passes on both phones. Crystal saves
a 1920 by 1080 H.264/AAC recording with 392 frames, a 33 ms first frame and a
33.667 ms maximum frame duration, followed by a 3992 by 3000 photo. The owner
confirms that Chimera's video startup freeze is gone and photos and preview
work. On Crystal, the owner confirms upright rear preview, front/rear
switching and normal video startup. The shared main rear-camera milestone
is complete; image quality and autofocus remain follow-up work.

Chimera's actual Camera recording contains 266 H.264 frames at 1920 by 1080
with AAC audio. Its first and median frame durations are 33.333 ms; the maximum
is 66.667 ms. The temporary app tracing is removed, without a desktop restart
or reboot. Buffer-recycle errors seen after still transitions remain a
separate logging/reliability follow-up; the accepted captures and provider
stability do not establish that every transition is error-free.

Evidence: `oneplus8-camera-shared-runtime.json`,
`oneplus8-camera-video-negotiation-chimera-deploy.json`,
`oneplus8-camera-rear-final-crystal-deploy.json`, and
`oneplus8-camera-rear-crystal-transition-analysis.json`, and
`oneplus8-camera-video-fixed-owner-analysis.json` in the flat artifacts
directory. The following sections preserve the bring-up history.

## Identification before streaming

The Semco IMX586 module uses CCI0 master 0, 7-bit address `0x1a`, a 19.2 MHz
MCLK0 on GPIO94, and active-low reset on GPIO145. The stock power sequence is:

| Step | Resource | Stock request | Delay afterward |
| --- | --- | --- | --- |
| 1 | PM8150 S5 and GPIO26 analog gate | 2.040 V, 300 mA load vote | 1 ms |
| 2 | BOB | 3.008–3.960 V, 250 mA load vote | None |
| 3 | GPIO156 second analog gate | High | None |
| 4 | PM8009 L5 actuator supply | 2.8–3.0 V, 600 mA load vote | 1 ms |
| 5 | PM8009 L1 digital supply | 1.104 V, 1.2 A load vote | 1 ms |
| 6 | PM8009 L2 auxiliary digital supply | Nominal 1.1 V, 600 mA load vote | None |
| 7 | PM8009 L7 I/O supply | 1.8 V | 1 ms |
| 8 | MCLK0 | 19.2 MHz | 1 ms |
| 9 | Reset | Deassert | 1 ms |

Load votes select regulator operating mode; they are not measured consumption.
The current mainline tree fixes L2 at 1.2 V. The diagnostic changes it to
1.104 V, the first PM8009 NLDO selector above stock's nominal 1.1 V request
(`320000 + 98 * 8000` microvolts). Tree preparation rejects any existing
consumer of that rail and any unexpected supply constraint.

The probe reads the 16-bit ID at `0x0016`, expecting `0x0586`. It always
reasserts reset, stops MCLK and releases its regulator votes and GPIO gates,
including on a partial power-up or read failure. Rails marked always-on in
the base tree remain governed by that policy. No streaming, configuration,
EEPROM, lens movement or calibration write is performed. There is no rear
media endpoint yet, so CAMSS will not wait for an unsupported C-PHY sensor.

Build the `hydraJobs.chimera-rear-camera-{probe,dtb,system,boot}` outputs on
native ARM builders. The probe verifies the exact selected kernel config
and exports and requires the persistent ccache wrapper. It is a development
module, not an upstream sensor binding. Keep the generic V4L2 driver separate
from this board-specific identification experiment.

## Physical identification result, 2026-09-27

Chimera read `0x0586` on the first boot and on two bounded leaf-driver
unbind/rebind cycles. All three completed cleanup. The six rear regulator
consumers have zero enable and load votes; MCLK0 has zero enable count;
reset GPIO145 and analog gates GPIO26/GPIO156 are low. Always-on base rails
remain enabled by their existing board policy.

The front camera still delivers four consecutive 1928 × 1088 RAW10 frames
through libcamera, each with 2,628,608 bytes. Enabling CCI0 changes the front
I2C adapter number to 22; discover sensors from their device-tree paths rather
than hard-coding adapter numbers. No image pixels were saved for this check.

Chimera retains the diagnostic system `gd0nq1sd0r6z646zfnj1f8b7c6w1cny5`
and boot `<runtime-boot-id>`. Its boot image has a verified
96 MiB padded SHA-256 of
`7beb09a7484adef8491906950b958b9035625bb39c28dfb08e73203ff1209f9e`.
The init program, encrypted-root policy and accepted camera applications
are unchanged. There are no failed system services. Crystal is unchanged.
Evidence: `oneplus8-camera-rear-runtime.json`, the deployment receipt and the
image audit in the flat artifacts directory.

## Remaining capture boundary

Stock routes the rear camera to CSIPHY0 using three C-PHY trios. SM8250 uses
CSIPHY revision 1.2.1: 34 settings per trio and rate-dependent delta tables.
The existing SM8150/OnePlus 7T Pro port uses revision 1.1 and 43 settings per
trio; its receiver table and board power wiring must not be copied unchanged.

The retained CAMSS endpoint parser accepts D-PHY only. Further work needs
C-PHY bus validation, CSIPHY lane and settle timing, rate tables, CSID PHY
selection, and matching clock calculations. Qualify a sensor-generated test
pattern before real scene processing. Stock offers a 4000 × 3000 binned
30 fps mode; autofocus, calibration, camera switching and capture reliability
remain separate hardware checks. Sensor identification alone proves none of
these capture functions.

Prefer the posted upstream series over constructing a new receiver port:

- David Heidelberg's [C-PHY v9 resend](https://lore.kernel.org/all/20260729-qcom-cphy-v9-0-1f8d9fdab037@ixit.cz/)
  supplies the common PHY, CSID and link-frequency handling. Its cover letter
  still identifies outstanding review work; it is not a merged guarantee.
- Qualcomm's [SM8250/SA8775P/SA8300 follow-up](https://lore.kernel.org/all/20260717231331.1229693-1-anusha.nandi@oss.qualcomm.com/)
  supplies common controls, rate-dependent SM8250 settings and endpoint-type
  validation. The authors report SM8250 testing on the earlier v4 base.

All 15 posted patches now have a host-only rebase onto the retained 7.1.9
source. Three context changes preserve the older CSID layout and omit the
absent SM6350 case. Upstream authorship is preserved in the flat
`oneplus8-camera-cphy-rebased-7.1.9.mbox` artifact. This series has not been
built or deployed; review found implementation gaps that must be resolved:

- The combined series still assigns no SM8250 C-PHY base lane table. Its
  SM8250 data-rate tables are declared but never selected.
- The rate-table search can leave its index beyond the last entry and then
  dereference it when the requested rate exceeds the largest table value.
- The pixel-rate fallback uses the inverse of the documented C-PHY factor.
  An explicit sensor link-frequency control bypasses this fallback, but the
  receiver helper still needs correction.

Use the exact stock CSIPHY 1.2.1 tables for the missing SM8250 configuration,
validate rate bounds, and match link-frequency units against the
[V4L2 relation](https://docs.kernel.org/driver-api/media/tx-rx.html#pixel-rate).
Keep aggregate bit rate, per-trio symbol rate and bus frequency distinct.
`oneplus8-camera-cphy-rebase-complete-audit.json` records the concrete gaps;
no receiver change is included in the retained identification image.

GNOME Camera 50.0 already has camera selection and a switch action. Once the
rear sensor produces a usable libcamera/PipeWire camera, test switching both
ways, photos and video in the existing application.

## Evidence

Flat artifacts are under `<artifact-directory>`:

- `oneplus8-camera-inventory.json`: stock Android B boot plus exact IN2017
  overlay, including supply phandles, pins and CCI/CSIPHY routing.
- `oneplus8-camera-stock-imx586-modes.json`: decoded Semco module with source
  SHA-256 `1517d6220b99be67de9e16ebd0355419bc75105c19ce8a1796ad0129c728fcd1`.
- `oneplus8-camera-rear-stock-source.json`: hashes and URLs for the stock
  power-sequence enum, regulator handling and CSIPHY 1.2.1 driver tables.
- `oneplus8-camera-reference-hotdog.json`: reference patch provenance.

Primary code:

- [OnePlus SM8250 camera power implementation](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/techpack/camera/drivers/cam_sensor_module/cam_sensor_utils/cam_sensor_util.c)
- [OnePlus SM8250 CSIPHY 1.2.1 registers](https://github.com/OnePlusOSS/android_kernel_oneplus_sm8250/blob/cad09e061ef6cf689a4a1e54d27562e0f042236a/techpack/camera/drivers/cam_sensor_module/cam_csiphy/include/cam_csiphy_1_2_1_hwreg.h)
- [GNOME Camera 50.0 camera selection](https://github.com/GNOME/snapshot/blob/50.0/src/widgets/camera.rs)

## Streaming implementation, 2026-09-27

The separate `rearStream.enable` development output now supplies an exact-kernel
CAMSS replacement and an IMX586 V4L2 module. It cannot be combined with the ID
probe. Both media endpoints are reciprocal; the front D-PHY lane mapping stays
unchanged. A package-local depmod override selects the replacement CAMSS module
without changing kernel parameters or rebuilding unrelated kernel code.

The receiver uses the rebased common C-PHY v9 series plus endpoint bus matching.
The unrelated Qualcomm Gen3 platform additions and unchecked shared rate lookup
are omitted. The local SM8250 patch adds all 102 stock CSIPHY 1.2.1 base writes,
its 12/24/24-entry rate bands, common controls 0x52/0x0e, and explicit bounds.
Stock per-trio bit-rate limits are converted to V4L2 bus-frequency limits with
7/32; unknown, negative and excessive rates are rejected. The inverted fallback
is corrected and tested against the real extracted C function, together with
both sides of every rate boundary. Other unimplemented C-PHY SoCs are rejected.

The sensor is adapted from Robin Snyders' GPL IMX586 reference driver, with
its original attribution retained. All 1,709 initialization writes and 100
mode writes come from the exact OnePlus 8 Semco module, in order. The first
mode is 4000 by 3000 RAW10, 7872 pixels per line, 3695 lines per frame,
875.52 MHz array pixel rate and 421.203125 MHz V4L2 link frequency. The latter
comes from the stock 577.65 MHz output pixel rate and 10-bit/three-trio C-PHY
relation. Physical clock behavior and settling remain hardware qualifications.

The provisional `oneplus,instantnoodle-imx586` binding keeps the verified
board-specific power sequence explicit. It is not an upstream generic sensor
binding yet; separating the module power arrangement and submitting a reviewed
binding remain upstream preparation. No actuator or calibration writes are
included. Standard controls cover exposure, analogue gain, blanking and a
16-bit Sony color-bar test pattern. Native crop and orientation metadata are
provided. Stream ownership holds one runtime PM reference and powers down
on start/stop failures. A host harness runs the actual power functions through
19 injected power-up failures and a repeat cycle using the same state.

Host tests and native module compilation pass. This section describes the
candidate implementation; hardware streaming results are recorded separately.


## First rear frames and the CAMNOC clock fault, 2026-09-27

Chimera now captures four consecutive 4000 × 3000 RAW10 sensor test-pattern
frames at approximately 30.1 fps. Each buffer contains 15,024,000 bytes with
5,008-byte row stride. The four buffers have identical synthetic-pattern
hashes; sampled Bayer values repeat correctly down the frame. The sensor
uses its full-array color-bar spacing, so the binned output spans four bars.
No scene image was saved for this check.

The initial receiver and sensor implementation already delivered hundreds
of thousands of CSI packets without CRC errors, but VFE write master 23
reported CCIF violation `0x800000` and completed no buffers. Overflow and
image-size violation registers stayed zero. Switching from payload-only
RDI to RAW10 decode/repack did not fix it; that experiment is not retained.

Live clock inspection found `cam_cc_camnoc_axi_clk_src` and its AXI branch
still running at 19.2 MHz. SM8250 lists the available rates on
`camnoc_axi_src`, but the VFE clock-name matcher recognized only the branch
`camnoc_axi`, whose rate table is empty. Adding the source name makes the
existing bandwidth calculation select 300 MHz for this mode. The same
payload-only RDI configuration then captures immediately, with zero CRC,
CCIF, overflow and image-size errors. This is a clock-selection fault,
not a reason to change the stock sensor timing or C-PHY settle values.

Afterward, the front sensor still delivers four sequential 1928 × 1088
RAW10 buffers at approximately 57.8 fps. The rear also delivers six processed
1000 × 750 ABGR8888 frames at approximately 30 fps through libcamera's
software ISP. The new IMX586 helper supplies Sony's reciprocal analogue gain
and the stock 64-code RAW10 black level. It preserves the reference author's
attribution and does not invent sensor control delays. Rear color correction,
focus and application-level switching still need qualification.

These tests use live replacement of the idle camera modules against the exact
booted 7.1.9 kernel. CAMSS must unload before IMX586 because it owns a sensor
subdevice module reference. No force unload or reboot is needed. WirePlumber
is stopped only for replacement and restored afterward. Sensors return to
runtime suspend and the test-pattern control returns to zero after captures.
Chimera's booted system remains `gahl919irbcwk5wkqnbqxd8mjn8j41w8` and boot ID
`<runtime-boot-id>`; Crystal is unchanged.

The final source-formatted module package is
`zl7hgys0aqc5x8bb4yzb4l5y0wiza0b9-oneplus8-camera-rear-stream-7.1.9`.
Its CAMSS bytes are identical to the tested live package `zcm5vlwv…`, SHA-256
`f06b9bfe9e306ac891004b13c2e3932d078b6a38a5cfc92deb0583308a10ca9f`.
Both native ARM builds use persistent ccache. Strict kernel checkpatch passes.
The boot image has not yet been updated with the clock correction.

Flat evidence:

- `oneplus8-camera-rear-clock-capture.log`: first rear RAW frames and clocks.
- `oneplus8-camera-rear-pattern-statistics.json`: synthetic Bayer samples.
- `oneplus8-camera-rear-clock-front-regression.log`: front capture afterward.
- `oneplus8-camera-rear-processed.log`: processed rear frame sequence.
- `oneplus8-camera-rear-repack-capture.log`: unsuccessful decode/repack test.
- `oneplus8-camera-rear-clocks.log`: original 19.2 MHz clock observation.
- `oneplus8-camera-rear-live-clock.log`: loaded module hashes and build IDs.

## Retained desktop camera update, 2026-09-27

System `46myrd6r54kzjm53v25jk7mbrf0ay7dh` now retains the qualified rear
modules, libcamera helper, sensor-specific color profile and rebuilt GNOME
Camera on Chimera. The existing boot image is identical; selecting the new
system makes the module package persistent without a boot-partition write or
reboot. Boot ID remains `<runtime-boot-id>`. Phosh, other
daily-use apps, RAM swap, encrypted-root policy and fingerprint records are
preserved. No system or user services have failed.

The stock-derived rear color profile selects the default CC13 IFE ambient
branch; CC13 BPS has the identical coefficients. The extractor first reproduces
the accepted front matrices. Twenty processed rear frames carry the expected
matrix and run near 30 fps. This is an initial profile; physical color and
focus qualification remains open. See `pkgs/oneplus8-camera-tuning/README.md`.

Both sensors now appear through PipeWire as Built-in Front Camera and Built-in
Back Camera, with respective rotation metadata of 270 and 90 degrees. GNOME
Camera is open for the owner's preview, orientation and switching check.
Native application tests pass all seven cases; pre-existing upstream
`DeviceExt` ambiguity warnings remain. This is live module and desktop
qualification, not a newly tested cold boot of the final module selection.
Crystal remains unchanged pending rear camera application acceptance.

Deployment and capture results are recorded in
`oneplus8-camera-rear-final-deploy.json` and
`oneplus8-camera-rear-capture-result.json` in the flat artifacts directory.

### Physical preview feedback and orientation correction

The owner confirms that Chimera's rear camera produces a recognizable picture
and switches with the front camera, but reports both inverted axes and a
green-purple color wash. This rejects the initial rear preview as qualified.
The rear mounting angle is corrected from the borrowed 90-degree value to a
270-degree value; the owner confirms the resulting preview is upright and
unmirrored after reboot. The sensor's
register orientation remains unchanged, avoiding a Bayer-order change.

The stock-derived rear CCM is loaded by both direct libcamera and WirePlumber.
A dark-scene capture cannot qualify white balance; a lit neutral reference is
requested before changing the tuning. Crystal remains on its accepted front
camera system until the rear corrections are tested on Chimera.

A 180-frame neutral-reference sequence after reboot runs at about 30 fps with
red/blue gains near 1.864/1.814. Its 5 by 5 grid is neutral within about 1–2
percent, but the owner still sees the color wash on colored scenes. Tuning is
not accepted. All 87 stock CC12/CC13 module roots were decoded: they contain
four distinct first-ambient profiles, with identity IPE matrices and only a
small change between the two CC13 IFE/BPS variants. A blindly selected alternate
stock matrix is not yet justified by this evidence.

### Colored reference, exposure timing and still-stream failure

The owner now describes the remaining defect as mostly pale or grainy colors.
Colored-object captures through BGR888 and XRGB8888 agree, as do synthetic
sensor bars: there is no evidence of an RGB/BGR channel swap. The scene used
roughly 12 times analogue gain. White balance is close on a neutral field,
but denoising, autofocus and broader lighting calibration remain unfinished.

IMX586 horizontal blanking is fixed at 3872 pixels. Reporting its minimum as
zero made libcamera use 4000 rather than 7872 pixels per line when calculating
exposure. The corrected read-only range reports the real 32.8 ms maximum
instead of 16.7 ms. This metadata fix is loaded on Chimera and verified with
60 processed frames; it is not a demonstrated cure for image noise.

Full-resolution still renegotiation exposed a separate libcamera 0.7.0 bug.
Two runs changed a 320 by 240 preview to 3992 by 3000, saved the first JPEG,
then aborted WirePlumber in `ControlValue::get<int32_t>()`. The simple pipeline
looked up delayed controls by request sequence after asynchronous processing.
CAMSS has no frame-start emitter here, so that history is never advanced by
`applyControls()` and can contain uninitialised values when callbacks drain.

`simple-frame-controls.patch` saves sensor controls with each raw frame. With
frame-start events it uses the hardware frame sequence; without them it reads
the directly applied controls, whose timing remains approximate. The IPA
validates types before access and completes a failed read without inventing
metadata. Six consecutive full-resolution stills pass on Chimera with a stable
WirePlumber PID and no invalid-control fallback. The native library build,
existing stream-format test and upstream style checker pass. Shared system
builds and Crystal activation are still pending.

Evidence: `oneplus8-camera-rear-still-repeat.log`,
`oneplus8-camera-rear-still-fixed-client.log`,
`oneplus8-camera-rear-still-fixed.log` and
`oneplus8-camera-rear-timing-capture.log` in the flat artifacts directory.

GNOME Camera 50.0 has no pinch-to-zoom or user-facing quality/resolution
selector. The retained Aperture patch selects the largest advertised still
size, while preview and video retain automatic mode selection. Track zoom,
explicit mode choices and a full-field preview separately from capture
reliability: the current software ISP crops smaller outputs instead of
scaling the whole sensor frame.

### Recorded video startup pause

The owner accepts rear photos, continued preview, upright video and audio, but
reported a freeze at the start of the saved recording. Two clips hold their
first frame for 7.473 and 7.739 seconds before continuing at roughly 30 fps.

The application trace identifies a downstream caps query in `pipewiresrc`:
the query takes 7.164 and 7.161 seconds in two recordings and returns 576
format/size combinations. The source then keeps its existing negotiated
format. Capture submission returns promptly and the first frame is already
encoded before this query, which explains the frozen first frame in the file.

`video-negotiation.patch` restricts the camera source to its current negotiated
preview format before starting video. It restores the advertised modes before
taking a photo, preserving full-resolution still capture and camera switching.
This does not change the selected video resolution or encoder.

A native GStreamer 1.28.4 fixture reproduces the multi-second gap with the broad
caps list. Applying the restriction at recording start delivers the first
frames about 33 ms apart, then successfully saves a 3992 by 3000 still after
video. The native Camera build and all seven existing tests pass, and the
shared systems are installed on both phones. The owner confirms normal video
startup on both, working photo/preview on Chimera and upright rear preview
with front/rear switching on Crystal. The final owner recording also verifies
that the multi-second frozen first frame is gone.

Flat evidence: `oneplus8-camera-video-start-app.log`,
`oneplus8-camera-video-start-broad.log`,
`oneplus8-camera-video-start-transition.log`, and
`oneplus8-camera-video-start-transition-analysis.json`. Test media stays in
tmpfs; only timing, format and status evidence is retained.

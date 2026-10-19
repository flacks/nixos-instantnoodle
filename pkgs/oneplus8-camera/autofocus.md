# OnePlus 8 rear autofocus

Chimera and Crystal now use the integrated autofocus camera packages. The
owner confirms near/far focus, saved photos and camera switching. Natural
colors and useful detail in full-resolution saved photos are requirements
still to qualify on both phones, not a reported acceptance result.
Recovery and capture-continuity improvements are deployed on both phones.
Recovery and two-photo checks pass on both phones. Crystal's rear-camera pink
whites remain an image-quality issue under investigation.

## Stock module and physical observations

The preserved Semco IMX586 sensor module identifies `imx586_lc898217xc` at
8-bit write address `0xe4`, or 7-bit I2C address `0x72`. Its position register
is `0x84`, with an 8-bit register address and 16-bit big-endian value. Stock
initialization writes `1` to `0xe0`, waits 1 ms, and polls byte `0xb3` for zero.
There are no deinitialization writes in the module. The stock actuator uses
10-bit position codes; that module limit is narrower than the controller's
11-bit interface.

On Chimera, a targeted read at the verified CCI0 master 0 path returns ready
status `0x00` and position `0x0200`. This was a register-read check, with no
actuator position, OIS, EEPROM or calibration write.

The separate EEPROM is at 7-bit address `0x54`. The stock schema and module
place signed little-endian macro/infinity words at offsets `0x24` and `0x26`.
Four-byte reads return:

| Device | Macro code | Infinity code |
| --- | ---: | ---: |
| Chimera | 904 | 222 |
| Crystal | 892 | 210 |

These are factory lens positions, not measured subject distances. Stock
applies a 20% macro margin and a -10% infinity margin, then clamps to its
10-bit actuator range. A calibrated dioptre mapping still needs the physical
reference distance; do not present an arbitrary normalized number as the
standard libcamera `LensPosition` control.

## Driver and integration

`lc898217xc.c` derives from Vasiliy Doylov's
[v5 driver submission](https://lore.kernel.org/all/20260411-media-i2c-lc898217xc-initial-driver-v5-2-c71ddcf40bad@mainlining.org/).
The local changes add the stock initialization and bounded ready poll,
propagate power/control failures, unwind resume failures, cache controls while
inactive, preserve the initialized position and stop runtime callbacks before
freeing controls. Upstream authorship is retained. The proposed binding uses
`vdd` for the I/O rail and `vana` for the motor rail; the OnePlus 8 supplies are
PM8009 L7 and L5 respectively. The unrelated SM8150 board's address and supplies
are not used.

`mobile.oneplus8.camera.rearFocus.enable` adds an opt-in lens node and standard
`lens-focus` link. The driver builds separately against the selected kernel's
exact config and exports, using native ARM and persistent ccache. Its unchanged
CCI helper is rebuilt only to provide modular symbols for modpost; the running
kernel's helper remains the deployed provider. Kernel, initramfs and unrelated
hardware behavior are not changed by building this development module.

The actual C power/control functions pass injected regulator, initialization,
read, timeout, position-write and suspend failure checks. All 13 DT tests pass,
including front-camera preservation, the correct actuator address/supplies and
rejection of focus without rear streaming. The final module builds on ideal
with warnings as errors and clean modpost. Its baseline kernel/config and
CCI dependency are verified. The initial module was built with the option disabled. The first integration
used Chimera’s separate focus profile while Crystal retained the camera baseline;
both phones now use the shared autofocus profiles recorded below.

## Remaining work

- Recovery and two-photo checks pass on Chimera and Crystal;
  the same robustness update is deployed on both, preserving boot and tuning.
  Host tests cover retry after an inconclusive search; the physical Chimera
  trace confirms scene-triggered retry and retained focus across capture.
- Qualify natural colors and useful detail from both front and rear cameras
  on both phones by inspecting saved photos at full resolution. Check neutral
  balance, colored objects, fine texture, noise and clipping under daylight and
  indoor light; preview appearance alone is insufficient.
- Track tap-to-focus, pinch zoom and explicit quality/mode controls in the
  separate app follow-ups below. Near/far focus and capture functionality have
  owner acceptance on both phones; final color/detail qualification remains open.

Flat evidence includes `oneplus8-camera-actuator-readonly.json`,
`oneplus8-camera-focus-calibration.json`,
`oneplus8-camera-actuator-build-preflight.json`, the build log/result,
`oneplus8-camera-autofocus-dtb-test.log` and the pinned reference manifests.
The EEPROM source layout is checked against the preserved stock binary and
the CamX EEPROM/actuator schemas and readers. No factory data is overwritten.

## First physical integration

The first Chimera image (`93bd274b`) reached Phosh, but the actuator probe
expired after 20 ms and held camera registration pending. A bounded stock
initialization measurement found status `0x20` until 87 ms, then `0x00`;
the DAC stayed at 512. Commit `f512e575` raises the timeout to 400 ms and adds
a slow-ready fault-injection case. Replacing only the unbound lens module
restored both camera registrations without a reboot. The final module is
`rnhrimdb6wick134h92mkbilfynf9q20-oneplus8-camera-actuator-7.1.9`.

`contrast_af.h` is a transport-independent search policy under development.
It performs coarse/fine searches, ignores stale and settling samples, takes
three-sample medians, requires contrast improvement, verifies the winning
position and restores the starting position on failure or cancellation.
The separate IPA prototype below first integrated this policy; the deployment
section records its later selection for normal Camera use on Chimera.
Run its synthetic convergence and fault checks with:

```sh
c++ -std=c++17 -Wall -Wextra -Werror contrast_af_test.cpp -o /dev/shm/oneplus8-contrast-af-test
/dev/shm/oneplus8-contrast-af-test
```

Standard V4L2 writes to 222, 512 and 904 match the physical DAC register,
followed by restoration to 512. Runtime autosuspend and reopening also pass.
The corrected module is retained in Chimera system
`rqvfzfpbyaks55fi1mqxyjala4k64hz0-nixos-system-chimera-26.11pre1031299.0bb7ec54c848`
without a second reboot; the focus boot image is unchanged. Source changes are
`93bd274b`, `f512e575` and `646559bd`.

The first optical comparisons were unsuitable: small previews were clipped,
and subsequent dark captures occurred while the owner had laid the phone on a
table with its rear camera facing down. The owner corrected the setup and
pointed the camera at printed text. This was a physical setup issue, not
observed evidence of a new sensor or actuator failure.

A full-field repeat with exposure fixed at 2000 lines and analogue gain code 0
confirms useful optical response. Sensor control readback remained unchanged at
every position. Central green-channel edge energy was 10.84 at DAC 222, 59.04 at
392, 10.86 at 562, 10.53 at 732 and 10.04 at 904; a repeat at 562 returned 10.91.
No sampled pixels were clipped. Mean green changed only from 132 to 123 across
the sweep, and the normalized edge score also peaked strongly at 392. The lens
and exposure controls were restored after capture, and temporary image pixels
were removed. Evidence is in `oneplus8-camera-focus-text-fixed-check.json`.
This proves the actuator can change optical focus; automatic convergence,
near/far behavior and user-visible sharpness still require qualification.

The separate `chimera-camera-autofocus-libcamera` IPA prototype builds
successfully on native ARM and passes the upstream stream-format test and
contrast-policy checks. Its output is
`z1x7ln1lq8cshzjkazp3d2lr9hml0px2-libcamera-0.7.0`. It requires explicit tuning limits, tracks the successfully applied
lens position with each raw frame, and leaves production packages unchanged.
At that checkpoint, per-unit tuning integration, physical autofocus and
image-quality acceptance remained pending. Evidence is in the flat `oneplus8-camera-actuator-ready-*`,
`oneplus8-camera-actuator-control-check.json` and
`oneplus8-camera-focus-ready-*` records.

## Automatic text focus

The first prototype converged at DAC 358 in 28.3 seconds, then reported
`AfStateFocused` for the remaining 402 of 850 frames, without a failed-focus
state. A subsequent fixed-exposure comparison measured edge energy 23.37 at
358, 25.62 at 392 and 14.74 at the original 512; the second capture at 358
measured 18.83. The selected position improves on the initial position, but
scene changes and global-versus-central scoring prevent treating this as an
exact optical calibration. See `oneplus8-camera-autofocus-text-check.json`
and `oneplus8-camera-focus-winner-check.json`.

The initial four-frame statistics cadence makes the conservative search too
slow. The next candidate computes focus statistics every frame only for
cameras with a lens, while preserving the existing four-frame cadence for
exposure, white balance and other ISP algorithms. Focus settling and median
filtering remain active; continuous-mode cooldown and persistence are adjusted
to preserve their approximate elapsed durations. Front-camera statistics
retain their previous cadence. The native ARM build passes the stream-format
and contrast-policy checks without compiler warnings. Output
`9n9r00i7mw0bi48rc3y6ywb319vkdh55-libcamera-0.7.0` is staged on Chimera;
a 30-frame front-camera smoke capture passes with its normal tuning, without
advertising autofocus. Existing missing-static-sensor-properties warnings
remain. With the owner restoring the text target, the faster prototype converged at
DAC 375 in 12.2 seconds and held focus for 267 of 450 frames, without a
failed-focus state. This is a static-text check, not yet near/far qualification. Production packages remain
unchanged. Evidence: `oneplus8-camera-autofocus-fast-build-full.log` and
`oneplus8-camera-autofocus-fast-front-smoke.log`.

## Shared deployment profiles

`mobile.oneplus8.camera.autofocus.enable` selects the autofocus library for
Camera, its PipeWire provider and direct libcamera clients. The unchanged
front tuning and per-handset rear tuning share one module. Explicit factory
calibration is required; missing, reversed and values outside the module's
10-bit range fail evaluation. The actual module boundary checks cover those
cases and both valid handset records.

Factory data lives in `system/machine/{chimera,crystal}/camera-calibration.nix`.
The `mkOnePlus8Autofocus` helper builds both profiles from their accepted camera
systems, including Crystal's full fingerprint stack. New Hydra outputs are
`chimera-camera-autofocus-system`, `crystal-camera-autofocus-system` and their
`-boot`/`-tuning` companions. Building a candidate does not select it on a phone.

The existing camera profiles retain exactly the same store paths. Chimera's
candidate reuses its installed focus boot image; only userspace needs switching.
Crystal needs the lens Device Tree link and matching actuator module; its kernel,
initramfs and encrypted-root policy must match its accepted image. Both profiles
built natively; the exact kernel and Crystal module derivations use the
persistent ccache wrapper. Camera’s seven capture utility tests pass. The
complete artifact audit verifies each lens module against its kernel, both
per-unit tuning files, shared applications and Crystal’s accepted fingerprint
stack. Crystal’s boot image differs only by the lens node and its sensor link;
Chimera’s entire boot image is unchanged.

Chimera retained system `hjn2w1rhvklqspngsgi4dl4xxn95n3da` from commit
`7f9fd19b` through a userspace switch. Its boot ID and Phosh PID stayed the
same, and no system services failed. The first deployment wrapper stopped
before mutation because its transient unit lacked PATH; the corrected wrapper
supplied PATH and the switch completed successfully. WirePlumber maps the new
libcamera and IPA, and logs the correct tuning for both cameras. The active
user manager and D-Bus activation environment were updated to the new tuning
without restarting the desktop. Normal Camera is open for the owner’s
near/far and photo check. This check has no short recording deadline.

Crystal’s candidate is `0fp66kj82yhilxzs0b6ijhgm0an8kaad`, with boot image
`vkxv2qn3qid6vl82pj1dj154m93bvid7`. It is staged, not activated. Its promotion
follows Chimera’s functional check. Flat evidence includes
`oneplus8-camera-autofocus-integration-audit.json`, the native build logs,
`oneplus8-camera-autofocus-chimera-deploy.json` and the stage logs.


## Physical acceptance and next camera controls

The owner confirms Chimera focuses at both near and far targets, takes photos,
and keeps the preview running. After Crystal's lens Device Tree reboot, its
near/far focus, saved-photo sharpness and front-camera switching also pass.
The owner requests natural colors and useful detail on both phones, especially
when inspecting full-resolution saved pictures. This is an image-quality
requirement, not confirmation that the current tuning meets it. Earlier reports
confirm improved colors and working focus/capture, but full-resolution quality
qualification remains open. Low-light denoising and additional sensor modes
remain later work.

Crystal retains system `0fp66kj82yhilxzs0b6ijhgm0an8kaad`. Its booted lens driver,
both camera registrations and unchanged fingerprint-record digest are verified.
Its Wi-Fi address changed to `192.168.1.154`; USB discovery on Ruin restored
access without another reboot. Evidence is in
`oneplus8-camera-autofocus-crystal-deploy.json` and
`oneplus8-camera-autofocus-crystal-live.json`.

The installed Snapshot 50.0 source has automatic mode selection and fixed JPEG
quality 95, with no live-view zoom, focus-target or quality selector. The
[upstream 51.0 settings](https://github.com/GNOME/snapshot/blob/51.0/data/org.gnome.Snapshot.gschema.xml.in)
and [capture implementation](https://github.com/GNOME/snapshot/blob/51.0/aperture/src/viewfinder.rs)
still lack a quality selector. Track these as shared, upstreamable app and
pipeline changes, separately from the accepted hardware baseline:

- [ ] Tap-to-focus with visible state and a real autofocus region. Transform
  coordinates through display rotation, preview crop, mirroring and zoom;
  carry the region through the camera control transport to the ISP.
- [ ] Pinch-to-zoom with a visible scale and reset to 1x. Apply the same digital
  crop to preview, saved photos and video, without claiming optical zoom.
  Start both front and rear cameras at 1x with the widest supported field of
  view for the selected mode; avoid an unintended preview-only crop.
- [ ] Stabilize the zoomed preview against hand motion, with smooth transitions
  between deliberate panning and small corrective movements. Measure latency,
  field-of-view loss and power cost; keep preview and saved framing consistent.
  This is a requested interaction goal, not a claim about Google Camera's algorithm.
- [ ] Track the subject selected by tap-to-focus as the phone or subject moves.
  Move the visible focus box and autofocus region together using current frame
  geometry. Report tracking loss and require reacquisition rather than silently
  focusing on a neighboring subject. Verify pan, zoom, rotation, occlusion and
  reacquisition with deterministic scenes and physical checks.
- [ ] Photo resolution selection from working advertised modes; retain the
  maximum supported capture as the default.
- [ ] Video resolution and frame-rate selection from validated combinations.
- [ ] Separate sensible JPEG compression and video bitrate presets from pixel
  resolution; preserve settings across camera switching and app restarts.


## Recovery and capture-continuity deployment

The next libcamera output, `af50argcbw0b9r9899ql4v5h2smhfqlg`, builds natively
and passes its stream-format and contrast-policy tests. Host policy checks also
pass with AddressSanitizer and UndefinedBehaviorSanitizer. It is deployed on
both phones through userspace switches, without reboots or Phosh restarts.

After an inconclusive search, a monitor learns the restored lens's settled
contrast, ignores stale lens frames and isolated changes, and waits for a
sustained scene change before retrying. A constant blank view does not trigger
repeated searches. The same monitor preserves the existing cooldown and
sustained-loss behavior after a successful focus, using the validated median
score instead of a single final frame.

The pipeline now carries its last successfully applied lens position into
configuration. A previously successful search can remain valid through a
reconfiguration within one second of the last frame, only if that position
still matches. This preserves focus through quick preview/still transitions;
failed, cancelled, moved or expired focus starts a new search. Logs explicitly
identify retained focus and scene-triggered retries.

Chimera retains system `pyjzrdm3wp834261184abjsj4s7hf4n4`; Crystal retains
`i39w0yqnr5nwca5hv7rzvdck3dzha74m`. Both boot images, tuning, root policy,
shared applications and fingerprint packages are unchanged. Neither system
has failed services. Chimera's owner confirms recovery after a covered lens
and two working photos. Its trace retains focus at DAC 358 through both
3992 × 3000 captures. This physical run shows a scene-triggered retry, but
not an inconclusive search; that path remains covered by host tests. Crystal's
corresponding physical check also passes. The owner reports pink whites
specifically on Crystal's rear camera and has a color reference board available.

Evidence: `oneplus8-camera-autofocus-recovery-audit.json`, both
`oneplus8-camera-autofocus-recovery-<device>-deploy.json` records and
`oneplus8-camera-autofocus-recovery-chimera-uat.log`.

## Full-field framing and Camera controls

The current CPU debayer crops smaller outputs instead of scaling the input.
Consequently, a 1920 × 1080 preview from the rear's 4000 × 3000 sensor mode is
already cropped. Matching its aspect ratio alone does not restore 1×.
The Camera candidate fixes raw input to the largest usable image and scales
it downstream, with one zoom control shared by preview, photo and video.
Compression presets are separate from the outstanding resolution selectors.
The initial controls update was retained on Chimera as
`5wgy1ql7zkc94gx8148dbq6sdllijmkh`, without rebooting or restarting Phosh.
The corrected input update now retains `dsm94s9mammk5j70z68djp85f0q1pm58`.
Crystal candidate `rdg0zpmyb59k2l0k96s47xrsjhp8n120` is built but not selected. The owner confirms both cameras start at 1× and capture works, but pinch
zoom fails and the full-field rear preview is slow. Crystal promotion is
held for the zoom correction.

A direct 120-frame rear capture at 3992 × 3000 delivers about 15.1 fps after
settling, before preview scaling or encoding. Efficient full-field video and
validated frame-rate choices still need work. Host synthetic captures verify
matching preview/photo/video zoom and reset. Transient still-size negotiation
warnings also occur with the previous source chain; they are recorded as a
baseline limitation rather than hidden by a passing test. See
`oneplus8-camera-full-field-performance.json` and the controls smoke logs.

The native ARM build passes 12 mode/encoding policy tests, a synthetic real
preview/photo/video zoom comparison, and the GTK settings/control smoke test.
Headless EGL fallback and existing still-size/decoder warnings are retained in
`oneplus8-camera-controls-native-detail.log`. The first deployment wrapper
stopped before mutation because `gapplication` was unavailable; the standard
GApplication D-Bus quit action completed the subsequent switch.

Crystal's first color-board capture contains a bright central hotspot: its
red and blue channels clip around 253–254 while green remains around 243–248;
the unclipped sides are cooler. Exposure was 32.8 ms at analogue gain 13.47.
This is unsuitable for a global white-balance correction. An evenly lit
repeat is requested. Only metadata/region statistics are durable; reference
pixels were held only in RAM and removed after analysis. `oneplus8-crystal-rear-board-baseline.json` records the
measurements and their limits.


## Pinch input and hardware acceleration follow-up

The physical zoom failure reproduces in a real GTK window: a full-size
controls overlay becomes the touch target, bypassing the sibling viewfinder's
pinch controller. The same overlay covers the 1× reset button. Commit
`d504fb65` moves the two-point gesture to the common overlay ancestor in the
capture phase and raises the reset control. Both hit-target checks fail before
the correction and pass afterward. A landscape allocation check also catches
reset/shutter overlap; follow-up `e3c887b8` moves the reset above capture
controls and checks three window shapes. All 14 native tests pass; the update is active on
Chimera without another reboot or Phosh restart. Physical acceptance remains
pending; pipeline zoom alone did not cover input routing.

The repeated Crystal board capture still clips its center: red/blue are near
253–254, while green is around 244–247. The sides are cooler, not uniformly
pink. The owner reports a good-looking preview after adjusting the setup.
Neither capture supports a global tint correction or proves the cause is
illumination rather than lens shading or exposure/headroom handling. No color
matrix was changed. Evidence: `oneplus8-crystal-rear-board-even.json`.

Chimera exposes a Qualcomm Venus encoder at `/dev/video15` and GStreamer
registers `v4l2h264enc`; Camera's hardware encoding setting is false. A single
synthetic 1280 × 720 NV12, 30 fps, 6 Mb/s H.264 test negotiates level 1, emits
stream errors, and logs a Venus firmware exception at uptime 10505 seconds:
`Exception: TID = Unknown IP = 0xb1856 FA = 0x0 cause = 0x0`.
Chimera subsequently reboots unexpectedly. Console pstore matches this test;
the separate dmesg pstore contains an older init panic at 87 seconds and must
not be attributed to it. No further encoder tests were run. The first reboot
leaves the modem in Sahara memory-debug mode; one unchanged-system normal
reboot restores cellular IPv4 and IPv6 HTTP 204 with no failed services.
Firmware/session recovery and valid H.264 level negotiation must be resolved
before enabling hardware recording. Registration alone is not qualification.

The installed libcamera uses CPU debayering. Its source contains an EGL
implementation, gated by build-time EGL/GLES dependencies, which the installed
library lacks. A process-scoped GPU trial should preserve color correction,
autofocus, full-field framing, and photo/video continuity, then measure frame
rate and CPU/memory load before changing either phone's default. This is
separate from Venus encoding and from implementing the Qualcomm hardware ISP.


A diagnostic EGL build now exists separately from both selected profiles:
`glwjdp76vzpswja4paz21aqmyq2058ip-libcamera-0.7.0`. Its native stream-format
and autofocus checks pass. Adding EGL/GLES headers/libraries enables the
existing shader path. Direct full-field rear captures of 120 XRGB8888 frames
at 3992 × 3000 measure 30.10 fps with GPU processing versus 15.18 fps with CPU
processing in the same build. Process CPU accounting was 2.75 seconds over
4.99 seconds elapsed for GPU, versus 8.53 over 8.71 for CPU. These runs use an
uncontrolled dark scene, finish at different gain/AF states, and do not prove
color, successful focus or application capture quality. No default was changed.
The package was transferred through authenticated SSH with a privileged store
import and matching NAR hash after ordinary copy rejected the local signing
key, which the phone does not trust. No trusted-key policy was changed.
See `oneplus8-camera-gpu-comparison.json` and its two capture logs.


The corrected Camera package is `v94y1m7f4sigk9czh3qp4786gc7gzgm2`.
The selected/live Chimera system, boot ID and Phosh PID were checked after
activation, with no failed services. Crystal remains on its accepted autofocus
system pending the owner's Chimera pinch/reset, zoomed-photo and landscape
shutter check. The 14 native tests pass; existing headless Fontconfig/EGL and
GStreamer negotiation warnings are recorded rather than described as clean.
The GPU comparison also confirms active `msm` DRM GPU-engine accounting.

## Stream recovery after direct camera diagnostics

The next Chimera check failed with “Could not play camera stream.” WirePlumber
reported `EBUSY` enabling the front sensor's `msm_csiphy2` to `msm_csid0` link.
The kernel media graph still had the rear sensor's `msm_csiphy0` link enabled
after the direct GPU/CPU captures. Only WirePlumber held camera device nodes;
no direct capture process remained. Libcamera's simple pipeline uses cached
link flags when deciding which competing links to disable. A long-lived
WirePlumber camera manager therefore retained stale routing state after the
separate diagnostic manager changed the kernel graph.

Closing Camera, restarting WirePlumber and reopening the same Camera package
restored front capture at 2320 × 1748 XRGB8888. The kernel graph now selects
the front route, and libcamera reports processed frames without the previous
negotiation errors. The system generation, boot ID and compositor PID are
unchanged; there are no failed system or user services. This was diagnostic
session cleanup, not a zoom or GPU-default change. Front/rear switching and
physical zoom acceptance are still awaiting the owner's repeat check.

Before any further direct `cam` or media-controller diagnostic, close the
desktop camera client and stop the camera provider. Wait for the diagnostic
process to exit and release its nodes, then recreate the provider before
reopening Camera. With the current shared WirePlumber service this briefly
interrupts audio, so avoid unnecessary direct probes. Do not leave an existing
libcamera manager alive across another process's media-graph changes, and do
not reset links underneath an active stream.

Evidence: `oneplus8-camera-pinch-stream-failure.log`,
`oneplus8-camera-stream-media-before.log`, and
`oneplus8-camera-stream-recovery-check.log` in the flat artifacts directory.

## Display rotation and EGL application profile

The owner now accepts Chimera's stream, front/rear switching, pinch zoom,
reset, zoomed-photo crop and landscape shutter access. A separate issue
remains: the landscape preview keeps portrait framing, although the owner
describes the scene as upright. The app previously relied on the camera's
fixed orientation metadata without consulting the applied display rotation.

Commit `5dea7579` adds the window monitor's DisplayConfig rotation to the
camera presentation path. It follows Phosh's applied orientation, including
manual rotation and rotation lock, rather than independently following the
accelerometer. The GTK paintable changes orientation without restarting the
stream or cropping away the full field of view. JPEG and MP4 capture tags use
the orientation at capture start; a later display turn does not change a
recording's saved orientation. Unknown display services and external cameras
retain native orientation handling. Physical validation is still pending.

All 17 host tests pass, including the actual paintable's portrait/landscape
dimensions, saved JPEG and MP4 tags, unchanged video orientation during a
display turn, monitor selection, zoom/capture continuity and GTK controls.
The native ARM application also passes all 17 tests. Its MP4 metadata-discovery
run logs an OpenH264 downstream negotiation error; the test proves saved
orientation tags, not clean MP4 decoding. Keep this diagnostic distinct from
the successful synthetic JPEG/WebM pixel checks and qualify playback on the
phone. A patch-export mistake after a style
hook rejected module ordering was caught during patch application, corrected,
and the build resubmitted; no faulty package reached a phone.

Rotation signs are explicit: [Wayland output transforms](https://wayland.freedesktop.org/docs/html/apa.html)
are counter-clockwise, while [GStreamer image orientation tags](https://gstreamer.freedesktop.org/documentation/gstreamer/gsttaglist.html#GST_TAG_IMAGE_ORIENTATION)
describe clockwise corrections. Tests cover all four quarter turns.

Commit `78accb55` adds `mobile.oneplus8.camera.processing = "gpu"` as an
experimental opt-in profile and native build outputs. The CPU default still
evaluates to the installed system before the orientation patch. The candidate
builds EGL-enabled libcamera and its matching PipeWire camera provider, using
NixOS's GLVND vendor configuration without an `LD_LIBRARY_PATH` override.
The GPU system containing rotation and the encoding preference lock is now
built as `x25608i1lnqfkaslyh7l9q9p9s8axzg2`, with Camera
`jdy4ahp1rjwjsimizj8iicplmic7bxhc`. All 17 native tests pass, with the same
MP4 metadata-discovery warning retained. The audit against Chimera’s installed
CPU system confirms matching EGL library/provider links and unchanged boot,
root policy, authentication, tuning, other apps and encoding preference.
Physical application qualification remains pending. Neither phone has switched
its processing backend.

Chimera now retains `b2ahhancgn8a44m7agcdvznbvygg55vr` with Camera
`yz2wi7s57a7jafrdwdm93gsjpvarjsia`. The switch preserves the boot ID and
compositor PID, with no failed services. The owner has been asked to check
portrait and both landscape directions, plus saved landscape photo/video
orientation and playback. Crystal's matching CPU system
`ky9gf8yi7lpn3bcpydjdg5ykyljwa7yp` is built and passes the shared-app and
fingerprint-profile comparison, but is not deployed pending Chimera acceptance.

Commit `4fb88fd6` keeps hardware video encoding disabled through a read-only
Camera preference until Venus is qualified. The built dconf profile and the
live handset both report the setting as false and not writable. This does not
disable the independent EGL processing trial.


## Photo resolution selection

The next app candidate adds a Photo Resolution row populated from the active
camera's discrete raw output sizes. Full resolution remains the default.
Smaller choices preserve the largest frame's aspect ratio and scale after the
ISP; they do not request a smaller cropped raw input. Non-discrete and
compressed-source sizes are not exposed by this first selector. Those cameras
retain automatic negotiated capture. This selects output dimensions from the
currently enabled modes; it does not enable additional sensor readout modes.

The saved choice persists across app restarts and camera switches. An
unavailable size falls back to full resolution on the active camera without
overwriting that preference. A setting change applies at the next photo,
never during an existing capture or video. JPEG compression remains separate.

All 18 host tests pass. A real synthetic pipeline saves smaller and full-size
JPEGs, checks their decoded dimensions and crop against the live preview, and
verifies the raw input remains full size and preview/video continue. GTK tests
cover selecting, restoring and persisting choices across capability lists.
Native ARM build and physical acceptance are pending. Neither handset has
received this candidate; Chimera retains the orientation trial awaiting its
owner's framing and playback check.


## Tap-to-focus control boundaries

Source inspection of the pinned PipeWire provider identifies three missing
parts before a tap can select a real focus region:

- Aperture currently creates a `pipewiresrc` element; the pinned GStreamer
  plugin has no camera-control or navigation-to-focus adapter. A tap needs to
  reach the authorized camera session without opening a competing libcamera
  manager or writing lens device nodes directly.
- PipeWire's `spa/plugins/libcamera/libcamera-source.cpp` maps unrecognized
  scalar controls through `SPA_PROP_START_CUSTOM + control_id`. It supports
  `AfMode` and `AfTrigger` as integer controls, but
  `control_value_from_pod()` rejects arrays and rectangle types. Standard
  `AfWindows` therefore cannot yet cross this boundary. Serialization and
  round-trip tests must include rectangle arrays and malformed inputs.
- The current simple IPA advertises `AfMode` and `AfTrigger`, but not
  `AfWindows` or metering selection. `SwStatsCpu` accumulates focus statistics
  over its configured statistics window. A requested focus region needs
  per-frame attribution and separate focus statistics so changing the target
  does not inadvertently change exposure/white-balance metering.

Presentation coordinates must account for letterboxing/cover crop, digital
zoom, camera mirroring and all four display orientations before mapping into
the sensor coordinate space. The visible target must reflect real request and
focus-state feedback, with cancellation on camera switch. A target animation
or a global rescan alone does not complete tap-to-focus.

The next backend slice adds a separate spatial sharpness accumulator to the
software ISP. Its window is expressed in raw input-buffer coordinates, and
the statistics echo the generation of the region actually applied by the
debayer worker. This prepares the asynchronous IPA path to reject scores from
older targets. The AF algorithm does not consume this generation yet, and
standard `AfWindows`/`AfMetering`, control transport and the application target
remain to be implemented.

Synthetic raw-frame tests cover 8-bit Bayer, unpacked 10/12-bit and packed
10-bit formats. They distinguish a textured corner from flat regions while
requiring identical colour sums and exposure histograms. They also cover
empty and clipped windows, extreme coordinates, non-exposure frames,
generation changes, return to the existing full-frame score and equivalence
between full-buffer statistics and cropped CPU line pointers. Host tests and
the upstream style checker pass. Both native ARM variants also pass the
stream-format, contrast-autofocus and spatial-statistics package checks. The
CPU library is `vndjkn09am51h6klmjzbsxw6g5ccc3h3`, and the EGL-enabled
library is `w3vncdy9fi0xhp08ad5gn2kgrzc6p91s`. This is commit `e68484d8`;
neither library is deployed.

Inspection also found that EGL statistics discarded the debayer crop origin
despite reading the original input buffer. The new path uses that origin;
the CPU path passes its already-cropped line-pointer origin explicitly. This
is covered at the statistics API boundary; physical GPU app qualification is
still pending. No phone has received this backend slice. Evidence uses the
flat `oneplus8-camera-focus-stats-` artifact prefix.

The control-side follow-up below refreshes `IPACameraSensorInfo` after selecting
sensor mode. Previously the simple IPA received geometry only at `init()`.
It also publishes `ScalerCropMaximum`, snapshots region parameters per request
and rejects mismatched frames or generations before pairing sharpness with
the applied lens position. These checks are required because preparation is
asynchronous and the statistics buffer is shared.

Host harness: `/dev/shm/oneplus8-libcamera-focus-dev.nix`, Meson build
`/dev/shm/oneplus8-camera-autofocus-libcamera/build-focus`. Test target:
`test/swfocusstats`; IPA compile target:
`src/ipa/simple/ipa_soft_simple.so`. The host test setup requires libjpeg
because enabling upstream tests adds the virtual pipeline, and uses
`debugoptimized` to satisfy the Nix toolchain's fortified compilation.

The patch `focus-window-controls.patch` implements `AfMetering` and
`AfWindows` in the simple IPA. It uses the first non-empty window after clipping
to the current analog crop; empty/all-outside windows fall back to full-frame
metering. Geometry is refreshed at mode configuration and the pipeline exposes
`ScalerCropMaximum`. The rear driver reports the full 8000 × 6000 array binned
to 4000 × 3000, so native windows must be scaled before raw-buffer statistics.

Each queued request retains its own region snapshot. The AF algorithm ignores
scores from another frame or an older region generation, resets search state
on target changes, and restores the previous lens position on cancellation.
Quick full-frame capture continuity additionally requires unchanged crop and
binning geometry; selected-region focus is not incorrectly retained as a
full-frame result. Invalid/unsampleable regions report failure rather than
leaving an active scan waiting indefinitely.

Tests against the actual AF class reproduce the missing control support and
an initial Auto-mode transition bug. The corrected tests cover explicit
triggers, two queued targets, delayed preparation, stale frame/generation
rejection, native-coordinate metadata, cancellation, first-usable/empty window
selection, repeated controls, full-frame reset and changed binning. Both the
AF and statistics tests pass on the host, and the upstream style checker is
clean. Both native ARM builds also pass the stream-format, contrast-policy,
spatial-statistics and real AF control checks. CPU library
`0afaria8xddq30lr7hsyxj9d61flc3vy` and GPU library
`7ix0zs8whg31km7jyca7pz2xm1gjzgd3` include this change (`dbae35f7`).
Evidence uses the flat `oneplus8-camera-focus-controls-` prefix.
Neither phone has received this code;
PipeWire/GStreamer transport and the visible application target remain work.
The frontend mapping must also account for the software debayer's small input
crop, in addition to display rotation, mirroring, digital zoom and letterboxing.


The full-decode diagnostic for the synthetic MP4 succeeds through EOS on the
host using `qtdemux`, `h264parse` and `openh264dec`. The file is a one-second,
320 × 240, 15 fps constrained-baseline stream. This supplements the orientation
metadata test; it does not close the native ARM discovery warning or replace
phone playback acceptance. Evidence: `oneplus8-camera-mp4-decode-diagnostic.log`.


## Front-camera landscape correction

The owner accepts rear-camera landscape framing and orientation, but reports
that the front preview is upside down in landscape. Both nodes advertise a
270-degree mounting rotation. The original composition applied the same
device-rotation direction to front and rear cameras. A new regression fails
with `rotate180` instead of `rotate0` for the front camera.

The correction reverses the display-rotation contribution for front-facing
cameras while preserving mounting orientation and preview-only mirroring.
This applies to capture metadata as well as presentation. It agrees with the
facing-dependent relative rotation described in the
[Android camera preview documentation](https://developer.android.com/media/camera/camera2/camera-preview),
while using this pipeline's already-normalized mounting tag. All 19 host tests
pass, covering both landscape directions, unchanged portrait/rear behavior,
and front/rear JPEG tags. A combined native build with photo resolution
selection is pending. The earlier photo-resolution candidate passed all 18
native tests but will not be deployed with the known front-rotation defect.


The combined correction is now built and deployed on Chimera as
`1jv05w5pzis214il7hv8z8x4bh1zy0g8`, with Camera
`cmh89mlqgbqgrwjdk64in0y8yszhjaa7`. All 19 native tests pass; the known MP4
metadata-discovery negotiation diagnostic remains recorded. Both system
audits preserve boot images, CPU backend, tuning, root/authentication policy
and the other shared apps. The switch preserves boot ID and compositor PID,
with no failed system or user services. Camera is open for the owner's front
preview, saved landscape photo and video-orientation check.

Crystal's matching CPU candidate `i0bjsczd5y627vdqswjv613ssalnzkyb` is built
and audited but remains undeployed. The previous GPU candidate `x25608...`
lacks this front-camera correction and photo selector; it needs a fresh build
before a GPU application trial. The stage/deploy helpers now accept an
explicit evidence prefix and target address, removing their hard-coded
Chimera address for future Crystal promotion. Evidence uses the flat
`oneplus8-camera-front-rotation-*` artifact set.

## Recording timer and zoom layout

The owner confirms Chimera's corrected front-camera preview and saved landscape
photos and videos are upright, with working playback. During video recording,
the elapsed timer covers the zoom indicator. Both were independent bottom
overlays; the recording state was absent from the earlier layout test.

The new regression loads the application's actual CSS and shows the elapsed
timer, including a long recording duration. It reproduces overlapping bounds
at 400 × 700. A shared horizontal status row now allocates the zoom reset and
timer separately, above the shutter. All 19 host tests pass; the layout check
covers portrait, landscape and desktop sizes, on-screen bounds, shutter
clearance and zoom button hit testing. Evidence:
`oneplus8-camera-recording-layout-{red,green}.log`.


Both native ARM variants pass the same 19 tests. The known synthetic MP4
metadata-discovery negotiation warning remains; the owner has separately
accepted real-phone saved video playback. Chimera now retains system
`s5zypcsaklkqqxfgj6jnnjwjm5difi6r`, Camera
`wrn59bi21fmdhckj4dxz6d90wbrzbvvj`, switched at 19:40 UTC without rebooting
or restarting Phosh. Boot ID and compositor PID are unchanged, and there are
no failed system or user services. The owner now confirms that the elapsed
timer and zoom multiplier remain separate and that tapping reset works.

Crystal's matching system `2qa9nsasa9bcfqjn7xq3j6scnx31slww` is built and
passes the boot/authentication/app audit and the shared camera/fingerprint
profile check. It was activated successfully at 20:42 UTC, with the live and
selected system matching, unchanged boot ID and Phosh PID, and no failed
system units. This captured update also carries the previously incorporated
sensor firmware-link cleanup; the sensor setup/RPC services restarted during
activation. Network access disappeared on the subsequent check, then recovered
over cellular. At 21:00 UTC the live/selected system, boot ID and compositor PID
still match, with no failed system or user services. The updated Camera is open
as `oneplus8-camera-recording-layout-preview.service` for Crystal's orientation,
zoom/reset, timer and playback check. The owner now confirms that all of these
checks work on Crystal, including both cameras in portrait and landscape. No
reboot or repeated deployment was attempted. The GPU variant
`ssj1m4qw1fynky2ny5i5fp62p6msgw7k` also builds with the current controls,
but neither phone has switched to GPU processing. The CPU camera backend,
tuning, boot images, root and authentication policy and other shared apps
remain unchanged. Implementation `6681929d` is merged into local master.
Flat evidence uses the `oneplus8-camera-recording-layout-` prefix.

## Typed focus-window transport

`pkgs/pipewire-patches/libcamera-rectangle-controls.patch` extracts the existing
SPA/libcamera control conversion into a tested private header and adds native
rectangle values. The wire representation is a SPA Struct containing signed
Int x, signed Int y, and a Rectangle of unsigned width/height. Rectangle arrays
use an outer Struct containing these element Structs; an empty outer Struct
means no selected windows. PropInfo describes the same element schema and uses
Struct as the array container. Existing scalar bool, int and float controls
retain their representation and support checks.

The regression fails against the original converter, which rejects rectangles.
Tests exercise real property-to-ControlList conversion, descriptor consistency,
negative/extreme coordinates, empty arrays, separated header/body parsing,
truncation, extra fields, wrong scalar/array shapes, unsupported camera controls,
and short output buffers. Host compilation, source integration and address/UB
sanitizer checks pass. Both native ARM PipeWire variants pass all 53 package
tests, including `libcamera-controls`. CPU output is
`pwkix5rq02512j3w1n6187s81qbx4055`; GPU output is
`frch7pyxx0p7k05hwyg3jc02i3sp2arl`. The logs retain Doxygen warnings in
unchanged upstream documentation and Fontconfig cache-directory diagnostics;
these are not control-test failures. No phone has received this patch.
Implementation `4012a82d` is merged into local master. Evidence uses
`oneplus8-camera-focus-transport-`.

Transport design boundary: `pw_stream_set_control()` only handles scalar
bool/float controls in this version; its stream parameters describe the client
stream, not automatically the physical source. The GStreamer adapter must bind
the exact selected camera node through the existing authorized PipeWire core,
resolve its advertised control names/types, and reject missing permissions or
stale/replaced nodes. It must not acquire a second CameraManager or bypass the
portal with a privileged helper. Rectangle transport alone does not provide
application commands, autofocus-state feedback or the visible tap target.

## Delivered crop geometry

The EGL renderer used an origin-anchored full-input projection even though its
statistics used a centred crop. A pixel-centre regression reproduces sampling
input x = 0.5 where the configured 3992-pixel output requires x = 4.5. Smaller
output modes also differed from the CPU crop. The correction uses the output
viewport with texture coordinates from the configured input rectangle. Texture
coordinate storage belongs to the debayer object, remaining valid until draw.

Both debayers now expose their actual input crop; the CPU value includes its
one-pixel Bayer-order normalization shift when applicable. Software ISP reports
that crop as request `ScalerCrop` metadata in native sensor coordinates. It
omits the inference if an intermediate pipeline changes sensor output geometry,
and does not advertise a new writable scaler control. The app can use this
metadata when mapping taps through rotation, mirroring, zoom and letterboxing.

Host tests pass for sampled pixel centres across full and cropped geometry,
and actual CPU/EGL configuration across unpacked and packed Bayer formats.
Existing focus statistics and AF tests also pass; the upstream style checker
is clean. Both native ARM packages pass all six configured checks, including
the real debayer configuration and geometry regressions. CPU output is
`gwj2082vxk2n94cd97n7f08sg04hpx0f`; EGL output is
`r4mzrwp3alhv4wp44y5f6l9f5babbfg5`. Implementation `cc100a9c` is merged into
local master. Physical GPU qualification remains pending, and neither phone
has received these changes. Evidence uses the flat
`oneplus8-camera-focus-geometry-` prefix.

## Autofocus result readback

The PipeWire source now exposes completed-request autofocus metadata through
readable `SPA_PARAM_Props`. Its `SPA_PROP_params` structure contains named
`libcamera.active`, `libcamera.metadata-valid`, `libcamera.stream-generation`,
`libcamera.frame`, `libcamera.control-cookie` and `libcamera.metadata` values.
The last value is a structure of control-name/value pairs for `AfMode`,
`AfState`, `AfMetering`, `AfWindows` and `ScalerCrop`, when the camera returns
them. Rectangle values retain the previously tested wire representation.

A client can attach a positive signed-64-bit `libcamera.control-cookie` in
`SPA_PROP_params` alongside a complete control batch. `PropInfo` advertises
this named parameter. Parsing is atomic, rejects malformed/duplicate commands
and cannot be used to inject metadata. The source echoes a cookie only after
the request carrying its controls has been accepted; old in-flight requests
keep their earlier cookie. A request-queue failure clears readback validity
without falsely acknowledging the failed batch.

Snapshots are synchronized between completion and main-loop reads. Main-loop
events publish actual metadata changes, avoiding a notification on every frame
when focus is unchanged. Sequence handling rejects older completions and
permits wraparound. Stopping, restarting and failed frames clear prior results;
each stream start has a new generation. The event source is destroyed after
completion handling stops. SPA hosts without main-loop utilities retain capture
support but do not advertise this readback feature.

Host tests cover real ControlList serialization, state transitions, cookies,
concurrent snapshots, sequence wraparound, short buffers and malformed command
objects; address/undefined-behavior sanitizer checks also pass. Source
compilation uses upstream's existing unused-parameter and partial-initializer
warning exclusions. Native package checks and application integration remain
pending. Neither phone has received this patch. Evidence uses the flat
`oneplus8-camera-focus-metadata-` prefix.


The first full ARM build caught an architecture-dependent serializer failure:
a Struct builder received an integer zero terminator where the variadic API
expects a pointer. The 32-bit frame number and constant Long bounds also had
incorrect variadic widths. Typed builders remove this ambiguity, and the
remaining Long descriptor arguments use explicit 64-bit constants. A focused
native sanitizer build reproduces the crash before the fix and passes after it.
The strengthened wire test checks the full unsigned frame range, a 64-bit cookie
and the cookie descriptor bounds. Both host and native sanitizer checks pass;
the corrected full packages are being rebuilt. No phone received the failing
package, and the dependent old system build was cancelled.


## Native validation and Chimera readback

The corrected CPU and GPU PipeWire packages both pass all 54 native ARM tests.
CPU output is `105050pl6vjf3c9y4ixkvlpva42h3x5g`; GPU output is
`ayxsnadhqb55vb3g6dl85pi344cpqjxl`. Camera rebuilt against the CPU package
passes all 19 native checks. The known synthetic MP4 metadata-discovery
negotiation warning and Fontconfig diagnostics remain in the test log.

Chimera retains system `5i3n7xpjfxkjxw0lcwvb0fasqr60b5rg`, with Camera
`s0rxw9vc4g5mhdxffy2rh6i6rrf43y5s`, CPU libcamera
`gwj2082vxk2n94cd97n7f08sg04hpx0f` and the corrected PipeWire source. Activation
at 21:51 UTC preserved the boot ID and Phosh PID; no system or user services
failed. WirePlumber restarted once to load the new camera provider. Boot image,
tuning, root policy, authentication and other requested apps are unchanged.
Crystal remains on its earlier app update, awaiting the owner's camera check.

A bounded diagnostic resolves the selected source by its current object serial,
then discovers control IDs and enum values from PropInfo. The registry omits
`device.api`, so it must be checked in the bound node's info. The old source
rejects the probe's capability guard before any control write. With the new
source, a 3992 × 3000 RGB stream delivers 900 frames and reaches EOS/NULL.
Its native ScalerCrop is (8, 0, 7984, 6000). A request for the native window
(3000, 2000, 800, 600) returns the exact rectangle, Auto mode, Windows metering
and cookie 726091 in completed-request metadata. The uncontrolled scene yields
an inconclusive search, correctly reported as AfStateFailed with the prior lens
position restored. This validates transport and attribution, not visual focus
accuracy for a chosen target.

Returning to Continuous mode, automatic metering and an empty window list
returns cookie 726092. Stream shutdown clears active/valid, cookie and results.
A second 180-frame stream reports generation 2, cookie 0 and the default global
continuous search, then reaches EOS/NULL. No image pixels are saved by either
probe. Camera is open again as `oneplus8-camera-focus-readback-preview.service`.
Its native PipeWire client has default `rwxml` permissions. The installed
WirePlumber portal policy grants authorized camera clients all permissions,
but this native client uses an unrestricted connection; a sandboxed portal FD
has not been exercised by this check. The app adapter must reuse the selected
source's existing core and check its actual permissions.

Evidence is flat under `oneplus8-camera-focus-metadata-typed-*` and
`oneplus8-camera-focus-readback-*`. The retained deployment receipt must not be
replayed. Remaining work is the GStreamer command/result adapter, stale-node
and lifecycle handling, preview-to-sensor mapping and the visible tap target.
GPU application qualification and physical focus-window accuracy remain open.


## GStreamer camera control adapter

The source now exposes a read-only `camera-state` structure and a
`set-camera-controls` action. It binds the selected object serial on the
source's existing PipeWire core, checks the bound node's libcamera identity and
actual permissions, and discovers control IDs and enum labels from PropInfo.
No second camera manager or privileged control connection is created.

Commands include selection generation, stream generation and a positive
64-bit cookie. The returned boolean means submitted, not focused. Applications
must wait for matching completed-request metadata. Selection changes, stopped
streams and missing write permission reject requests. Readback rejects older
stream generations and late frames, including sequence wraparound, and cannot
revive a stopped generation. Notifications are coalesced off the PipeWire loop;
property reads copy an immutable snapshot. Close detaches listeners before the
stream releases its core.

Host tests use the actual libcamera serializer and command parser, covering
rectangles and arrays, scalar ranges and labels, full-width cookies, short
objects, short output buffers, invalid values and stale generations. Rejection
initially left local builder frames dangling; saving/restoring builder state
fixes the reproduced hang and allows a valid command after rejection. The real
GStreamer plugin also passes API reflection, concurrent property reads,
notification read-back and rejection without an active camera. Both Meson tests
and address/undefined-behavior sanitizer checks pass. The plugin builds under
PipeWire's warning flags. Native ARM and live GStreamer-source checks are next;
this adapter has not been installed on either phone, and the touch UI is not
implemented yet. Evidence uses `oneplus8-camera-gstreamer-` in the flat artifact
directory. Crystal's earlier app acceptance is complete; no new owner check is
pending for that update.

The first complete ARM package passed all 56 tests, but the live source probe
caught a startup crash before frames or commands: PipeWire's
`pw_node_info_free()` does not accept NULL. Initial registry setup called it
before a node-info event arrived. Conditional cleanup fixes that path. A new
private-server test reproduces the crash, then passes three real core
open/READY target-change/close cycles after the correction. The harness supplies
its own private socket and permissions without connecting to desktop services.
All three host tests now pass. The corrected native package and live probe
remain pending. Each diagnostic ended with normal Camera reopened; the system,
boot ID and Phosh process stayed unchanged. Evidence includes the retained
startup backtrace and lifecycle RED/GREEN logs.


## GStreamer source hardware validation and shared app acceptance

The corrected CPU PipeWire package `634jnv4v6rmrllvg0pisd7jbm6x9rl54`
passes all 57 native ARM tests, including the private-server lifecycle test.
The rebuilt client `px796dxfgby0czgd14d9hqc39cll1v2k` passes on Chimera's
rear camera through the real GStreamer source. The old installed plugin fails
its API guard before opening a stream. The candidate processes 23 frames,
returns the requested (3000, 2000, 800, 600) window with full-width cookie
5124095448449040, then returns continuous/global metering with cookie
5124095448449041. These are completed-request acknowledgments; this short test
does not establish a successful focus search or physical target accuracy.

Stale selection and stream generations are rejected. Changing the selected
serial while the old stream exists immediately disables controls. NULL clears
the result and rejects commands; reopening advances stream generation from 3
to 4, starts with cookie 0 and rejects the prior command. No image pixels are
retained. The normal Camera is reopened, no system or user services have
failed, and boot ID, Phosh PID 1142 and system `5i3n7xpjfxkjxw0lcwvb0fasqr60b5rg`
are unchanged. This isolated plugin check does not install the adapter into
the normal app generation. The sandboxed portal-FD path and GPU app pipeline
remain unqualified. Evidence is `oneplus8-camera-gstreamer-live.log` and
`oneplus8-camera-gstreamer-live-result.json` in the flat artifact directory.

The owner also confirms Crystal's retained camera update: both cameras in
portrait and landscape, pinch/reset zoom, separate timer/zoom indicators and
landscape video playback. Smaller Photo Resolution and Full Resolution both
save and open with unchanged framing and a working preview. This closes the
pending Crystal app checks. Chimera's timer/zoom separation and reset were
already accepted; its photo-resolution selector has not received a separate
physical check. The acceptance artifact is
`oneplus8-camera-recording-layout-owner-acceptance.json`. Tap-to-focus mapping
and UI, natural colors and full-resolution detail, video quality choices, GPU
app qualification and hardware encoder qualification remain on the roadmap.


## Tap-to-focus application integration

The application now maps taps to native focus windows and shows the requested
white outlined square. It uses the existing source's generation/cookie API,
requires actual AF descriptors and checks returned region, mode, metering and
AfState before showing green success or amber failure. The outcome stays
visible briefly and fades; normal continuous/global autofocus is restored after
that feedback. A search has a 20-second deadline. Camera stop/switch cancels the
local request and timer, and callbacks from a retired source cannot update the
replacement. Commands remain asynchronous; no competing camera owner is added.

The square projects the actual native window back through the current crop,
zoom, rotation and selfie mirror, including clipping at the visible edges.
It therefore stays attached to the selected part of the scene when zoom or
orientation changes. Screen-reader announcements describe progress and outcome.
The click gesture bubbles after buttons, while pinch keeps its existing capture
phase and claim behavior. The fixed-focus front sensor has no AF controls and
does not pretend to support tap focus.

Geometry reads negotiated caps and the crop properties of Aperture's own
camerabin components. It rejects unavailable or inconsistent geometry rather
than guessing a full-sensor mapping. Both GtkPicture borders and videoscale's
integer borders are included, including pixel aspect ratio and asymmetric
rounding. GStreamer's 1.28.4 navigation scaling only scales coordinates by frame
size; it does not subtract added borders, so it is insufficient for this path.
The authoritative reference is gstvideoconvertscale.c in the GStreamer 1.28.4
source. Changes to camerabin's named internal elements deliberately disable the
feature until the mapping and its pipeline test are adapted.

Eleven focused host tests pass, including all quarter turns/reflections, zoom,
border rejection, integer crop clipping, forward projection and parsing a real
adapter snapshot. A synthetic coordinate-coded RGB frame passes through the
real wrapper/viewfinder pipeline at 1×, 2×, 3.3× and back to 1×; selected native
regions agree with the delivered pixels. The existing photo/video and GTK
controls smoke checks pass. These checks retain the existing compiler, Mesa
software-rendering, Fontconfig and synthetic MP4 discovery diagnostics; no
new GStreamer criticals remain. The native ARM package and physical focus/UI
accuracy still require qualification before deployment to Crystal. Evidence:
`oneplus8-camera-focus-geometry-*`, `oneplus8-camera-focus-client-check.log`,
`oneplus8-camera-tap-focus-host.log` and `oneplus8-camera-tap-focus-ui-host.log`.


The native ARM application `fxcmxrin1mg7xam4p48xylhiy16g0i4w` passes all
30 checks (28 Aperture and 2 Snapshot). The installed-output trial opened on
Chimera at 23:27 UTC as `oneplus8-camera-tap-focus-preview.service`, PID 15939.
Its process maps confirm GStreamer adapter `634jnv4v6rmrllvg0pisd7jbm6x9rl54`.
Only the owned Camera process was replaced; boot ID, Phosh PID 1142 and system
`5i3n7xpjfxkjxw0lcwvb0fasqr60b5rg` are unchanged, with no failed services.
The package is rooted for the trial but is not the system's installed Camera
yet. Startup has the existing irrelevant AMD Vulkan-driver probe warning;
no stream error was reported in the initial journal. The owner has been asked
to check the square and focus on detailed rear-camera subjects, repeat after
zoom/rotation, and save a photo. That physical check is pending; do not replace
or restart the trial while the question is outstanding. Native test, staging
and open receipts use the `oneplus8-camera-tap-focus-` artifact prefix.

## Tap-focus feedback and preview acceleration priority

The owner reports that the square appears at the correct tap location, but a
zoomed rear-camera view does not focus on the selected blue cable coil instead
of nearby screen text. The square changes state, yet the intended subject
remains blurred. This is a failed physical focus check, not acceptance based
on the returned metadata. Rear preview is also sluggish; the owner prioritizes
a fluid camera experience and asks to qualify hardware acceleration now.

The saved trial trace contains searches lasting about 12 seconds, including
different selected windows that repeatedly converge to the same lens position.
That alone does not identify a mapping fault. Two known limitations require
follow-up: the UI clears regional focus and resumes whole-frame continuous
autofocus two seconds after displaying its result, and the statistics score
uses horizontal differences of raw green samples. Neither is yet proven to
explain this particular blue-cable result. Test explicit region retention,
two subjects at different distances, and a score sensitive to both edge
directions before claiming reliable target focus. Evidence:
`oneplus8-camera-tap-focus-owner-trace.log`.

Android's [CameraX focus API](https://developer.android.com/media/camera/camerax/configuration#focus-and-metering)
maps taps through preview geometry to sensor metering rectangles. Object
recognition is not a prerequisite for selecting a focus region. The
[Android AF state machine](https://source.android.com/docs/core/camera/camera3_3Amodes)
separates the requested region, scan trigger and reported algorithm state.
[Sony's IMX586 specifications](https://www.sony.com/en/SonyInfo/News/Press/201807/18-060E/)
list image-plane phase-difference AF. Our current software ISP instead uses
contrast searches; it does not consume phase-detection data.

- [x] Qualify the current EGL processing library, PipeWire provider and Camera
  together on Chimera, including actual app smoothness, colors, front/rear
  switching and photo/video continuity. Keep Crystal on its accepted backend
  until that check passes. The earlier direct 30 versus 15 fps comparison
  does not establish app performance or reliable focus.
- [ ] Fix regional-focus retention and qualify selection of a foreground
  object against a detailed background while zoomed.
- [ ] Investigate IMX586 phase-detection stream layout, mode support and
  factory calibration before implementing PDAF-assisted autofocus. Preserve
  the stock calibration and Android reference system. Face/object tracking
  can be evaluated separately after basic regional autofocus is reliable.

The cable was more than 30 cm from the rear camera, according to the owner.
Keep that distance with the reproduction case; do not assume a too-close
subject explains the failure.

The refreshed packages built natively on Ideal with local ARM emulation
disabled. Provider `qlhxdzwvq5sh1nq9adb293phbgxxl3c5` passes all 57 tests;
Camera `dkcr245f6jb89sp6901fib2m3jj0zi2b` passes 28 Aperture and 2 Snapshot
tests. The existing headless Fontconfig and synthetic MP4 discovery diagnostics
remain in the native log. The GPU library is
`r4mzrwp3alhv4wp44y5f6l9f5babbfg5`. All three outputs are staged and rooted on
Chimera, with authenticated import and matching store hashes.

The application trial opened at 23:55 UTC in
`oneplus8-camera-gpu-tap-preview.service`, PID 17330. WirePlumber PID 17301
maps the GPU library/provider; Camera maps its matching GStreamer adapter.
The first provider activation was correctly rejected by the maps check: the
runtime file named `90-oneplus8-camera-gpu.conf` sorted before NixOS's
`overrides.conf`, leaving the CPU SPA path effective. The corrected owned
runtime file is
`/run/user/1000/systemd/user/wireplumber.service.d/zz-oneplus8-camera-gpu.conf`.
The superseded file is removed. No system generation, boot or Phosh restart
occurred; no system/user services failed. Crystal is unchanged.

The owner has an untimed check for rear preview smoothness at 1x, colors,
front/rear switching and photo/video capture. At the initial post-open check,
the application had not started a camera stream, so loaded libraries alone do
not prove GPU processing or an app frame rate. Verify EGL activity and actual
preview/capture behavior when the owner opens the preview. The prepared
`oneplus8-camera-gpu-tap-observe.py` reads only process/GPU counters, not pixels;
it has not run yet. Build, staging, activation and initial logs use the flat
`oneplus8-camera-gpu-tap-` evidence prefix. Do not replay the activation script.

GPU processing remains separate from the unqualified Venus hardware encoder;
its preference stays disabled. Regional focus remains unqualified.

The owner now accepts the GPU trial: rear preview is smoother, colors are
normal, and switching, photos and video captures work. Subsequent logs confirm
EGL/OpenGL ES 3.2 through Mesa 26.1.4. The rear source is running, and the
provider's single `msm` DRM client accumulates about 5 seconds of GPU engine
time over a 17-second observation. Its three file descriptors share a client
ID and must not be added together. These counters prove active GPU work,
not an exact presentation frame rate. The ISP's two benchmark summaries are
16.359 and 13.958 ms per frame; neither alone measures end-to-end preview.
The updated live log and `oneplus8-camera-gpu-tap-observation.json` preserve
that evidence without images. Focus searches still report
inconclusive results in this session, so this acceptance does not close the
regional-focus defect or its wider optical-quality checks.

Chimera now retains the reproducible `chimera-camera-gpu-system` output
`pqqx2xn8sn2hbqdl9n2xv1rh8h7hrj8b`. The userspace switch completed at about
00:04 UTC on September 28 without a reboot or Phosh restart. The audit checks
identical kernel/initrd/module links, root/authentication settings, tuning,
core audio units and other applications. The existing boot image is not
rewritten by this switch. The app/provider/library are the same outputs the
owner tested. The runtime override and its SPA symlink are removed; the
declarative WirePlumber unit selects GPU processing. The selected system now
roots the packages, so their three redundant trial GC roots are removed too.
Camera is reopened as `oneplus8-camera-gpu-preview.service`, PID 19041;
WirePlumber PID 18559 maps the expected GPU provider/library. There are no
failed system or user services. Crystal remains unchanged. Evidence:
`oneplus8-camera-gpu-tap-system-*` and `oneplus8-camera-gpu-tap-retained.json`.


## Successful regional focus retention, September 28

Commit `eccbe164` fixes two reproduced retention defects. Snapshot no longer
returns to whole-frame continuous autofocus merely because the successful
focus square has faded. A successful tap leaves the one-shot lens position
locked; another tap starts a new search. Failed or timed-out searches retain
the existing automatic fallback, guarded by selection, stream and request
cookie. Explicit camera stop/switch still clears application feedback.

The simple IPA now retains the AF mode and native metering window together
with the verified lens position through a short preview/still reconfiguration.
This uses the existing guards: less than one second of inactivity, unchanged
crop/binning geometry and unchanged applied lens position. It assigns a fresh
region generation and restores the corresponding input-buffer window. A
regional result is never relabeled as a whole-frame result. Changed geometry,
a moved lens or a longer interruption still starts normal continuous AF.

The app regression exercises the actual GLib timer against a source implementing
the camera-control signal. It failed before the fix because successful feedback
sent a new whole-frame command. It now checks that successful feedback does not
send that command, failed feedback retains fallback and stale ownership cannot
change controls. The existing rendered-pixel geometry and photo/video controls
smoke tests pass. The IPA regression drives the real AF class to a synthetic
sharpness peak, clears active state exactly as IPASoftSimple does, then checks
mode, window, lens, generation and pending-search state after reconfiguration.
It failed on the previous mode reset and passes with the patch; moving the lens
invalidates retention. Source formatting and whitespace checks pass. Patch-file
context lines naturally contain a leading diff space before C++ tabs.

The native ARM builds passed with local emulation disabled: the library
autofocus checks, all 57 provider tests, and 28 Aperture plus 2 Snapshot tests.
Known headless Fontconfig and synthetic MP4 diagnostics remain in the logs.
Both patches are shared Nix inputs. This is not a claim that the earlier blue-cable
focus failure is resolved: initial distance selection, score directionality,
search latency and foreground/background physical qualification remain open.
Successful focus locking can require another tap after moving to a new subject.
The GPU processing accepted by the owner remains enabled on Chimera; Crystal is
unchanged. Evidence uses the flat `oneplus8-camera-focus-retention-` prefix.


A read-only stock-reference check during the native build found concrete
starting points for later PDAF work. The preserved
`oneplus8-camera-stock-com.qti.sensormodule.semco_imx586.bin` names
`imx586_pdaf`. Its existing decoded mode table describes a second stream for
4000 × 3000 binned modes: VC 0, data type `0x34`, 992 × 1488, 10 bits and
stock stream type 2, alongside the image's VC 0 / data type `0x2b`.
The full-array mode also lists that second stream; the unbinned 4000 × 3000
crop lists 248 × 1472 instead. The 2000 × 1128 and 1296 × 736 high-speed modes
list only the image stream. These are decoded stock declarations, not observed
Linux packets or a verified phase-pixel layout. The second stream is a PDAF
candidate; confirm the schema's type meaning and capture routing before using
it. The current driver exposes one RAW10 image format and no frame descriptor
for an auxiliary stream. No sensor registers or firmware were changed by this
inspection. Preserve the existing module and calibration evidence when tracing
packet extraction and the stock phase algorithm.


Commit `58a31243` exposes `crystal-camera-gpu-{libcamera,pipewire,app,system}`
through the same small GPU-profile helper as Chimera. Evaluation proves that
the library, provider and app derivations match across phones, while Crystal
keeps tuning `wld77rdk9qzlpfx2bbajikzkym2nfdpc`. Chimera's system output is
identical before and after this refactor. The Crystal system candidate is
`mj1vbqxlxqz9pfq9m0h1sww1lafh2iw8`; its build passed using the same native
packages. The host comparison preserves kernel/initrd/modules, root and
authentication, fingerprint configuration, tuning and other applications. This prepares promotion only: physical focus acceptance is still pending
before Crystal deployment, and its running configuration is unchanged.
Evidence: `oneplus8-camera-focus-retention-shared-eval.json` and
`oneplus8-camera-focus-retention-crystal-build.*`.


Chimera retains the focus candidate `r98gr8dsbhh4irz71p2srw49zamgpkms-nixos-system-chimera-26.11pre1031299.0bb7ec54c848` after the
00:41 UTC userspace switch on September 28. Camera is
`40nrmd8j6h75k2pnf90r08d4vpggxj4d-snapshot-50.0`, the camera provider is
`85dl9j2n8zn9whjab37q5s5rssbxpmmn-pipewire-1.6.7` and GPU libcamera is
`6105avsg9xwdikfibkzr5g1w7588835y-libcamera-0.7.0`. Authenticated staging imported and verified
17 new store paths. Artifact comparisons preserve the kernel, initrd, module
links, root/authentication, calibration, core audio and other applications.
The existing boot image is untouched; boot ID and Phosh PID 1142 are unchanged.
The standard mobile boot-loader warning appears in the successful switch log.
There are no failed system or user services.

Camera opened in `oneplus8-camera-focus-retention-preview.service`, PID 20670;
WirePlumber PID 20270 maps the expected GPU library/provider, and Camera
maps the matching GStreamer adapter. The initial journal retains the existing
irrelevant AMD Vulkan probe warning; no stream error is reported at startup.
The owner has an untimed foreground/background check: select a nearby detailed
object more than 30 cm away, verify it stays sharp after feedback fades and
inspect a saved photo. This physical check is pending. Leave the application
available while awaiting feedback. Crystal's new system is built and host
checked, but has not been staged or deployed. Deployment/open receipts use
the `oneplus8-camera-focus-retention-` prefix and must not be replayed.


## Photo reset investigation and GPU resource ownership (September 28)

The owner accepts regional focus on Chimera: the selected foreground object
stays sharp after feedback fades and in the saved photo. The owner then reports
an unsolicited reset while taking another photo. This blocks promotion of the
prepared GPU candidate to Crystal; it does not invalidate the observed focus
result.

The boot ID changes from `<runtime-boot-id>` to
`<runtime-boot-id>`. The prior journal ends at about
00:47:55 UTC during rear-camera reconfiguration and EGL initialization after a
still capture. There is no normal shutdown sequence, recorded OOM kill,
thermal shutdown, fresh panic or GPU fault explaining the reset. The saved
console belongs to the previous long-running boot. The separate dmesg pstore
again contains the already documented init panic at 87 seconds, not this
incident. Existing Venus runtime-PM underflows and DSI messages are retained
as evidence, not assigned causality. Hardware video encoding remained disabled.
The exact cause of the whole-device reset remains unproven.

The reset leaves SDX55 in Sahara memory-debug mode after the early image
transfers, with three failed modem services. One normal reboot of the unchanged
`r98gr8dsbhh4irz71p2srw49zamgpkms` system recovers cellular IPv4 and IPv6
HTTP 204 and leaves no failed system or user services. The recovered boot ID is
`<runtime-boot-id>`. No partitions, firmware, generations,
boot images or modem configuration were changed. Read-only evidence and the
recovery receipt use `oneplus8-camera-spontaneous-reset-20260928-` in artifacts.

Inspection of the installed GPU backend finds two independently reproducible
resource leaks: each frame overwrites an EGL image handle without destruction,
and each stream restart overwrites an EGL context handle. The former is also
reported in the reviewed upstream change
<https://patchwork.libcamera.org/patch/26319/>. Its scope-guard cleanup is
backported, with an import-result check to avoid invalid-handle cleanup after
an unsuccessful import. The worker releases its current EGL binding and
context during stop, before its thread exits. The shared EGL display stays
available to other clients in the process.

`release-egl-resources.patch` is restricted to the GPU library variant. A
counted EGL boundary test executes the actual DebayerEGL and eGL code with
small memfd frames. Before correction it separately catches an unreleased
image after one frame, an unreleased context after stop, and invalid cleanup
on failed import. The corrected test covers 12 successful frames across three
starts, a drawing error, failed import and repeated stop. Geometry, crop,
statistics and actual autofocus-retention tests remain green. Memfd DMA-sync
warnings in this host harness are expected; no physical camera or GPU is used.
Native packaging runs the same lifecycle check with the ARM library. Evidence
uses `oneplus8-camera-egl-resources-`, `oneplus8-camera-egl-context-` and
`oneplus8-camera-egl-import-` prefixes. This fixes confirmed resource leaks;
physical still-capture stability and their relationship to the reset still
need qualification. No claim of a resolved hardware reset is made.


The complete native build passes: library lifecycle/AF/geometry checks,
57 provider tests, and 28 Aperture plus 2 Snapshot tests. Existing headless
Fontconfig and synthetic MP4 negotiation diagnostics remain. The new system
is `/nix/store/n86xscdyfkmgg8v8hmhl16hw92ng7n4s-nixos-system-chimera-26.11pre1031299.0bb7ec54c848`; Camera is `/nix/store/pbwahvy7hg0ln75ya3s1bmy1ahza3qw4-snapshot-50.0`, provider
`/nix/store/q9b9gajprws0g4c76dy5na6qgln19xhh-pipewire-1.6.7` and libcamera `/nix/store/s55m9chr96vsn2l50ay8h318fmxysz0c-libcamera-0.7.0`.
Seventeen new store paths were imported and verified. The configuration
comparison preserves kernel/initrd/modules, root and authentication,
fingerprint setup, core audio, calibration and other installed apps.

The userspace switch at 01:25 UTC succeeds with boot ID and Phosh PID unchanged.
Post-switch 5G IPv4 and IPv6 return HTTP 204 with no failed system or user
services. Camera runs as PID 3754 in
`oneplus8-camera-egl-resources-preview.service`, with WirePlumber PID 3337.
Their process maps and the provider environment confirm the intended packages,
GPU mode and existing calibration. Hardware video encoding stays disabled.
The gallery reports an unreadable JPEG from the interrupted 00:47:53 UTC
capture; it is preserved, not treated as a new capture failure.

Kernel messages are streamed off-device, and a bounded read-only observer
records boot identity, process RSS, memory/CMA availability and DRM counters.
No image pixels are recorded. The owner has a five-photo check, including a
zoomed shot, with a 30-minute observer window. Physical stability remains
pending; neither these tests nor the code inspection proves the reset cause.
Crystal remains unchanged, and its older prepared GPU image must not be
promoted because it lacks these cleanup fixes.

- [ ] Separate the camera SPA/GStreamer plugin packaging from the compiled
  Snapshot UI where possible, preserving adapter compatibility checks. A
  libcamera-only change currently rebuilds PipeWire and the GTK/Rust app,
  unnecessarily lengthening hardware iteration.


## Photo qualification, Crystal promotion and preview detail — 2026-09-28

The owner confirms that all five requested Chimera photos, including a zoomed
shot, save without another reset. File metadata records nine new JPEGs during
the monitored interval. Through 01:49 UTC, 203 resource samples retain the same
boot ID. WirePlumber RSS ranges from 42,052 to 129,972 KiB; Camera ranges from
125,588 to 705,112 KiB while running. Camera later exits with status 0 and the
modem remains connected over 5G. Cellular IPv4 and IPv6 HTTP 204 were checked
through the actual bearer interface, `qmapmux0.0`. This is a bounded passing
photo check; the original reset cause remains unproven.

Kernel messages, the Camera/WirePlumber journal, process memory, open FDs and
DRM counters are saved under `oneplus8-camera-egl-resources-` in artifacts.
No image pixels are copied. Duplicate DRM client IDs must not be added
repeatedly. The journal includes ISP benchmark averages around 10–27 ms for
individual measured sections; these are not end-to-end frame rates or a full
capture of compositor latency. Existing DSI error messages and the previously
interrupted JPEG are distinguished from new capture failures.

Crystal now retains system
`/nix/store/xgsy0s7n3dzca0lckhsmi8z49n5cd252-nixos-system-crystal-26.11pre1031299.0bb7ec54c848`,
using the same qualified Camera, provider and GPU library as Chimera. Its own
`tuning` path remains `wld77rdk9qzlpfx2bbajikzkym2nfdpc`. Seventeen new store
paths were imported and verified. Kernel, initrd, root, fingerprint and other
authentication configuration, core audio, calibration and other apps compare
unchanged. The switch retains boot ID `<runtime-boot-id>`
and Phosh PID 1181. Camera PID 7557 and WirePlumber PID 7187 map the intended
packages and GPU configuration; no failed system or user units are present.
A front/rear preview and repeated-photo owner check is pending. Evidence uses
`oneplus8-camera-egl-crystal-`, with the system build under
`oneplus8-camera-egl-resources-crystal-build`.

Crystal's post-switch data check does not pass: the modem is registered and
powered on, but no cellular bearer is active. NetworkManager first records
an unknown-APN rejection and then IPv4/IPv6 call throttling. The existing
Google Fi profile still requests `h2g2`, with automatic APN selection off.
One normal connection retry also encounters throttling. Wi-Fi is available;
no radio reset, APN change or reboot is used. The runtime firmware provider
starts as part of normal activation and exits without serving an image read.
Do not report Crystal cellular data as verified by this camera deployment.

The owner reports occasional sluggishness and a zoomed preview that looks
softer than saved photos. Code inspection finds that Aperture's raw source
passes through `aperture-preview-scale` before `wrappercamerabinsrc` applies
its digital zoom. A preview thus enlarges an already reduced image, whereas
full-resolution still capture retains more source detail. A synthetic real
GStreamer test reproduces the distinction at 4× zoom: a two-pixel checker
loses all contrast when resized first, while cropping first retains its
96-level standard deviation and exactly matches the native crop. This is a
scaling-order reproduction, not yet a production app fix or hardware result.
Evidence: `oneplus8-camera-preview-detail-repro.py`, `.json` and `.log`.

Current image processing uses exposure and white-balance adjustment, black
level, color correction, gamma and GPU demosaicing. No ML model, multi-frame
fusion or super-resolution is added by these changes. Remaining CPU resize
and buffer transfers need timing before assigning the observed sluggishness
to a particular stage.

- [ ] Crop digital zoom from the native frame before reducing preview size;
  keep saved framing, focus-window mapping, rotation and capture continuity.
- [ ] Measure frame pacing and latency across ISP, provider, scaling and
  rendering, then move or remove costly copies/scaling where justified.
- [ ] Recheck distant text in preview and saved photos after those changes.

## Directionally balanced focus statistics — prepared, not deployed

Commit `c861c28a` adds vertical green-sample gradients to the existing
horizontal focus metric. The regression through the real statistics path
initially reports 937,500 for a striped target and zero after turning its
detail sideways. The corrected metric scores both directions equally,
normalizing each axis by its edge count and the region's mean intensity.
Only the preceding sampled row is retained; its capacity is reused and
history is cleared between frames. No lens search timing or calibration is
changed. Absolute score values change; the search uses relative contrast.

Host and native ARM checks pass for rotated detail, reduced contrast,
exposure scaling, packed RAW10 and unpacked 8/10/12-bit formats, crop parity,
small/empty regions, frame history, exposure metering and AF retention. The
GPU resource tests also pass. Native library output is
`/nix/store/mx4vqlc0gkf31w51n8xln3g4k7yd7xgj-libcamera-0.7.0`, built on Ideal
with local jobs disabled. Evidence prefix: `oneplus8-camera-focus-directions-`.
Both deployed phones retain the prior qualified library. Pipeline and
physical focus/performance qualification of this candidate remain pending.


## Native-frame zoom release — 2026-09-28

The owner confirms Crystal's GPU front/rear previews and repeated zoomed
photos work without reset. Its 180-sample observer completes on the same boot.
The later disabled modem state is intentional: the owner switched Cellular
off during the camera check. Preserve that setting; it is not evidence of
another modem failure. The earlier APN/throttling result remains recorded.

The owner requests Crystal for testing the next release, with Chimera synced.
Commit `939d67da` moves digital zoom ahead of Aperture's raw-preview resize.
A source bin exposes camerabin's standard zoom property, disabling the
wrapper's later digital crop. Its crop follows negotiated native input,
and focus-coordinate mapping includes that crop before the remaining
transforms. Compressed sources retain their existing path.

The actual Aperture/camerabin test first fails with a mean pixel error of
96 on a fine target at 4× zoom; the corrected pipeline preserves native
detail. A separate input-resize test then reveals a crop larger than the
replacement frame. Clearing the applied crop on stop allows negotiation;
new caps restore the selected zoom. A color-ramp check verifies the resulting
pixels, not just frame delivery. All 28 Aperture and 2 Snapshot host tests
pass, including focus mapping, capture framing, photo sizes, saved rotation,
video and reset. Existing headless Mesa, X keyboard and Rust warnings remain.

Source commit: `aec6b7c` in the Snapshot development checkout. Evidence prefix:
`oneplus8-camera-native-zoom-`. The shared release also includes the already
native-tested balanced focus statistics. Full native app/provider/system
builds are in progress; no new deployment or physical acceptance is claimed
by this section. The superseded build is cancelled only after its shared
provider finishes, to retain that work while compiling the corrected UI.

## Native zoom deployment — 2026-09-28

The owner confirms the preceding GPU cleanup works on Crystal: front/rear previews and repeated photos, including zoom, pass without reset. Its 180-sample observer stayed on the same boot. The owner intentionally disabled Cellular; preserve that setting. That disabled state is not evidence of a modem failure.

The next camera release is now deployed to Crystal first, then synced to Chimera as requested. Native-frame cropping before preview resizing preserves zoom detail. Balanced horizontal/vertical focus statistics improve scoring of detail in different directions. The actual pipeline regression first showed mean pixel error 96, then passed with error below 3 after the fix. A separate stopped-source/input-resize regression passes after clearing the applied crop on stop and restoring selected zoom from new caps. All 28 Aperture and 2 Camera tests pass on host and native ARM; all 57 provider tests pass. Existing headless X/Mesa and synthetic decoder-negotiation warnings remain recorded. No ML or hardware video encoder was added.

Implementation commits c861c28a and 939d67da are merged into canonical master. Clean canonical build 74b3f493 matches the feature build exactly. The ARM builders were Ideal and Pyrocene with local jobs disabled. Both phones use Camera 0v9irv9c7xfa828f803adbdxnx1648z7, provider 26jhvxpyinzw4v8432am62ijf0ay0xxg and libcamera mx4vqlc0gkf31w51n8xln3g4k7yd7xgj. Crystal retains its own tuning wld77rdk9qzlpfx2bbajikzkym2nfdpc; Chimera retains n1gyqys5fkjk8959vigc1rgfa40sh359.

Seventeen new store paths were transferred and verified on each phone. Crystal retains system 627i3rdcq7yyaidfj3pfgzh5bxvid7vy and Chimera z9w6vsjb0s595wbl7fg86235ysr28apn. Live and selected generations match. Kernel, initrd, root layout, authentication, fingerprint configuration, core audio and unrelated apps compare unchanged. Neither phone rebooted or restarted Phosh. Crystal boot <runtime-boot-id> and Phosh PID 1181 remain; Chimera boot <runtime-boot-id> and Phosh PID 1138 remain. Camera and provider process maps match the intended packages and GPU mode. No failed system or user units. Crystal Cellular remains disabled/low power; Chimera cellular IPv4 and IPv6 return HTTP 204 through qmapmux0.0.

Camera is open on both phones. Crystal physical qualification is pending: compare zoomed detail, tap-focus targeting and saved photo/video. This deployment does not claim physical acceptance of the new zoom/AF release. Bounded read-only resource observers are running; no camera pixels are saved by them. Evidence prefix oneplus8-camera-native-zoom- in the flat artifacts directory. The earlier unsolicited reset cause remains unproven; frame pacing, full-resolution quality, video controls and hardware encoder qualification remain open.

## Preview timing isolation — 2026-09-28

The bounded Chimera probe discards all image data. Each path delivers 180
frames; the summaries discard the first 20. These are headless timing
measurements, not sensor-to-display latency or a visual quality comparison.
The installed system, boot and Phosh process stay unchanged. Camera is
reopened as PID 50859 in `oneplus8-camera-pacing-restored-preview.service`.
The previous observer tied to the intentionally closed Camera PID is stopped;
Crystal's independent owner check remains pending.

| Path | Settled source delivery | Added source-to-sink time |
| --- | ---: | ---: |
| Native 3992 × 3000 GPU ISP | 20.46 fps | Not measured by Gst tracer |
| PipeWire, full native frame | 20.77 fps | 0.68 ms mean |
| CPU scale to 1280 × 960 | 21.28 fps | 29.01 ms mean |
| GPU upload/scale/download to 1280 × 960 | 18.10 fps | 12.10 ms mean |

CPU scaling itself averages 28.68 ms (95th percentile 32.55 ms). The GPU
prototype reduces that measured path but also lowers overall delivery; it
is not integrated. Pipeline tracing adds overhead, and the paths run
sequentially rather than simultaneously. The native trace independently
shows alternating roughly 33 ms and 66 ms sensor timestamps. ISP benchmark
order and code identify approximately 28.9 ms for demosaic submission/wait
and 17.4 ms for CPU statistics, executed serially. Scheduling and buffer
backpressure still need separation from these processing costs.

Inspection finds colour sums and exposure histograms calculated on all
frames when autofocus is enabled, although those results are valid only
every fourth frame. Source candidate `649e245` skips only the unused colour
calculation; every green focus sample and both directional gradients remain.
Host tests cover focus parity on intervening frames, metering-frame sums and
histograms, Bayer encodings, directional response, crop geometry and EGL
resource lifetime. The candidate passes native checks and an alternating direct-camera
comparison, but has no meaningful performance gain: baseline runs give
20.81 and 21.09 fps, versus 21.18 and 21.00 fps for the candidate. Statistics
remain about 16–17 ms in both cases. The candidate is therefore retained
only as an experiment, not added to the shared configuration. Neither
running provider nor application was replaced by this experiment. Another candidate for measurement is overlapping GPU execution
with independent CPU statistics while retaining output synchronization and
resource lifetimes.

Evidence prefixes: `oneplus8-camera-pacing-` (probe, traces, summary and
analysis script) and `oneplus8-camera-stats-cadence-` (candidate checks).

Native candidate output is `j0r91im7xpzznpczky7ghjs4bhnz2462-libcamera-0.7.0`.
Its patch is retained as `oneplus8-camera-stats-cadence-candidate.patch` in
artifacts; source branch `experiment/colour-statistics-cadence` preserves
commit `649e245`. The main source work continues from deployed `7346d37`
on `perf/gpu-statistics-overlap`. All four 180-frame comparisons terminate
normally, with the installed system, boot, Phosh and reopened Camera intact.
Crystal's observer completes 180 samples without a changed boot or failed
connection; this idle observation is not a substitute for the pending owner
zoom/focus/capture check.


## Live pinch freeze diagnosis, 2026-09-28

Crystal's owner reported that zoom freezes Camera while the phone remains
responsive. Boot ID, Phosh and WirePlumber were unchanged; memory and I/O
pressure were zero at inspection. PipeWire reported `No supported formats
found` and `not-negotiated` in the native zoom source.

The app trace establishes a concurrent crop update during a CAPS query. The
forward query used one pair of margins and the reverse query used the next
pinch value: a 1720 × 1292 crop was mapped to 4012 × 3016 rather than the fixed
3992 × 3000 sensor frame. Intersecting those impossible dimensions returned
EMPTY. A simple native crop/scaler test passed; this was not sensor failure or
an out-of-memory freeze.

Snapshot commit `e76797e` queues the requested zoom, applying crop changes at
the next input buffer on the streaming thread. Initial caps and restart
handling remain in place. A deterministic real-pipeline regression injects
a pinch halfway through a CAPS query: the old implementation returns EMPTY,
and the correction preserves the fixed source dimensions. Fractional live
zoom, native-detail/restart checks, focus mapping, photos and videos remain
covered. Host checks pass 28 Aperture and 2 Snapshot tests. Nix integration:
`f8a4651a`, `serialize-native-zoom.patch`. Native build and physical acceptance
are tracked in the release evidence.

Evidence is flat under `artifacts/oneplus8-camera-live-zoom-*`, including the
app trace, exact RED/GREEN results and native crop baseline. No camera images
were retained. The separate GPU/statistics overlap candidate built as
`660h9xdh1x8vm6ri2nx2kic368sf8v1f-libcamera-0.7.0`; it is not deployed or part
of this fix. Its Nix changes are preserved in
`oneplus8-camera-gpu-overlap-pending-nixos.patch` for later measurement.

### Live pinch correction deployment

Native ARM checks also pass all 30 tests. Clean canonical master `f8a4651a`
builds the same three outputs as the feature branch. Crystal and Chimera
now run `w33rm9yyzq3lm32in74xnrwz4b4xp0px-snapshot-50.0`; systems are
`pbkbpmzswrd1xx89grag13f2x0h9vbys` (Crystal) and
`70h1hi96m29dgn6xyyihnd9hg6mk6akp` (Chimera). Thirteen new store paths were
transferred and verified per phone. Both current and selected systems match.
Boot IDs and Phosh, WirePlumber and core audio processes remain unchanged;
there are no failed services. Crystal Cellular remains disabled/low power;
Chimera cellular IPv4 and IPv6 both return HTTP 204.

Camera is open as PID 59259 on Crystal and 58896 on Chimera, in
`oneplus8-camera-live-zoom-preview.service`. The physical Crystal check is
pending: repeated pinch on both cameras, then a zoomed photo and short video.
No claim of visual acceptance is made yet. Kernel, initrd, encrypted root,
fingerprint configuration, calibration and unrelated apps compare unchanged.

Crystal's owner initially confirmed repeated zooming, a zoomed photo and a
short video, then withdrew the broad acceptance after a recording froze.
The original acceptance journal covered a Camera process that had already
exited; the reopened process did log negotiation errors. That receipt
(`oneplus8-camera-live-zoom-acceptance.json`) does not establish reliable
zoom during recording. The streaming-thread correction remains necessary,
but a second failure is described below. Chimera has the same correction
installed, without a separate physical acceptance claim.

## Zoom during MP4 recording, 2026-09-28

Crystal starts rear-camera recording normally, then freezes after zooming.
The native trace shows `qtmux` rejecting a change in pixel aspect ratio from
499/500 to 714/715 while the encoded dimensions remain 1400 × 1050. Native
crop rounding slightly changes the image aspect; the scaler compensates by
changing pixel aspect, which an active MP4 stream cannot accept. The app can
then block in the stop-capture event after the stream has failed. This is
separate from the earlier concurrent crop query race.

The host MP4 test now changes fractional zoom repeatedly during recording,
reproducing the same refusal (1/1 to 477/476) before the fix. Snapshot
`822fa46` fixes the raw source's scaled output to square pixels, allowing the
existing scaler to add small borders. The compressed-camera path is
unchanged. All 28 Aperture and 2 Snapshot host tests pass, including live
MP4 zoom, completion and saved square-pixel metadata. Shared Nix integration
`a819edba` adds `stable-recording-pixel-aspect.patch`. Native build and device
qualification are pending; this is not yet a physical acceptance claim.

Evidence prefix: `oneplus8-camera-record-zoom-`, including the actual current
app journal, bounded thread backtraces, native encoder trace and host
RED/GREEN logs. No camera images or credentials are saved by these probes.

## Background camera power, 2026-09-28

The owner reports Crystal reached about 7% after Camera was left open
overnight. The app only reacted to the compositor's suspended-window state;
ordinary focus loss did not release its source. Camera was already closed
when inspected at 13:25 UTC. USB charging is stable (about 262–282 mA into
the battery), and capacity subsequently rises to 8%. This does not establish
the precise overnight energy cost of Camera or exclude other contributors.

Snapshot `1c99719`, integrated by Nix `82928f92`, adds a 30-second background
timeout and Preferences choices for 30 seconds, one minute and never.
Returning to Camera resumes preview. Recording, an active countdown and
photo completion are protected; compositor suspension still releases an
idle preview immediately. Aperture retains an explicit paused state to
prevent queued starts and camera reconfiguration from reopening the source.
Host checks pass all 28 Aperture and 3 Snapshot tests: real pipeline release
and resume, a queued-start race, actual GLib timeout, capture/countdown timer
cancellation, and persistent preference binding. The combined native build
also includes the MP4 zoom correction; the earlier recording-only build was
superseded. Device qualification remains pending. Evidence prefix:
`oneplus8-camera-background-`.

The owner tried two 65 W chargers; both rapidly alternated charging and
disconnected sounds without a charging indicator. USB is stable and remains
connected by request. Record this as a new Crystal charging-source issue,
with no assumption that it has the same cause as older Chimera failures.
The device TODO retains the follow-up; no charger or driver experiment is
performed during this low-battery camera update.

Hardware encoding remains disabled. The earlier Venus synthetic test caused
a firmware exception and subsequent reboot. Qualify valid H.264 level and
format negotiation, session teardown and recovery with bounded synthetic
recording before exposing that path in Camera. Preview uses the GPU ISP,
but the encoder only matters during recording; it cannot substitute for
releasing an unused camera.

### Offline hardware encoder audit

The running Chimera kernel is 7.1.9, output
`34vmhra86n0h9qq9wm9bjdfkiacs9zb0-linux-qseecom-app-lifecycle-7.1.9`.
Its exact source's `drivers/media/platform/qcom/venus/venc_ctrls.c` defaults
the H.264 level control to 1.0, and `venc.c` passes that selected level to
`venus_helper_set_profile_level`. No applied kernel patch touches Venus.
The earlier 1280 × 720 at 30 fps smoke log confirms encoded level 1 and a
parser warning that the permitted frame rate is only 0.4 fps. Explicit
valid level negotiation is therefore a concrete first correction to test;
this does not establish the cause of the firmware exception. No new encoder
operation is performed. Exact source identities and hashes are recorded in
`oneplus8-camera-venus-level-audit.json`.

The deployed GStreamer 1.28.4 source confirms that
`gst_v4l2_video_enc_negotiate` obtains downstream allowed caps and
`negotiate_profile_and_level` writes their level choices through
`VIDIOC_S_CTRL`, accepting the first exact driver result. If no level was
selected, it reads the existing control instead. An explicit output level
constraint can therefore exercise valid negotiation in the next synthetic
test; it has not yet been tested on hardware.

### Combined recording and background update deployment

All 31 native ARM checks pass (28 Aperture and 3 Snapshot), including the
real pipeline and GLib timeout cases. Canonical master reproduces all three
build outputs. Both phones now run
`rmmfarpyqdb91a1mzdn7clkfccj6ymj4-snapshot-50.0`; retained systems are
`n10y9l0rh4rla0966nyababkyjj39wbr` on Crystal and
`yyspwj2qp34wg3jgnna5mi032h6qgvn2` on Chimera. Thirteen new paths were
transferred and verified on each phone. Current and selected systems match,
boot IDs and Phosh/WirePlumber processes are unchanged, and no services fail.
Crystal retains Cellular disabled/low power. Chimera's real cellular IPv4
and IPv6 HTTP 204 checks pass. The default timeout reads 30 seconds on both.

Camera remains closed after deployment. Crystal rises to 12% on stable USB;
both PipeWire camera source nodes are suspended. A bounded source-state
observer records only node states, app PID and battery status, not image
buffers. Owner qualification is pending: rear recording with live zoom,
stop/playback, then background for about 45 seconds and return to preview.
This baseline proves released sources with the app closed, not yet timeout
release while an inactive Camera window remains open.

The previous host build cache had been collected, requiring dependency
rebuilds. Two reusable indirect GC roots in artifacts, named
`oneplus8-camera-current-chimera` and `oneplus8-camera-current-crystal`, now
retain only the current systems and their shared store dependencies. Reuse
these names for later releases rather than creating per-release cache roots.

### Owner recording acceptance and tap-focus follow-up

The owner confirms Crystal's rear recording, live zoom, playback, background
release and preview resume work on the combined update. A metadata-only
inspection of the new 26.14-second clip reports 1400 × 1050 H.264 video with
square pixels and an AAC audio stream. The source observer also sees suspend
and resume while the same Camera process remains alive. The observer is
stopped and its final state trace is saved; this is not an overnight battery
measurement. Camera was closed afterward and Crystal reached 12% on USB.

The same check exposes a tap-to-focus regression. Do not treat the accepted
recording and power behavior as overall camera acceptance. The installed
package is reopened with Aperture focus logging to distinguish rejected taps,
negotiated geometry, and camera-control metadata after source restarts. No
new kernel, provider, tuning or encoder change is made during this diagnosis.

### Low-battery charger check and focus diagnostics

The owner clarifies that tapping currently produces no focus square; earlier
attempts left a few stray pixels at the tapped location. Before reboot,
Crystal's rear source still publishes valid autofocus metadata, but no tap
request is logged. Snapshot `10c6b73` / Nix `182b3fcc` adds debug-level reasons
for rejected taps. Its app-only ARM build succeeds and all 31 tests pass;
the diagnostic package `8i812i1jidi8dgiw6g4md6ihmyzd3kms` is not yet deployed.
An expanded synthetic pixel-mapping check with differing source aspect ratios
passes, so this has not reproduced or fixed the physical focus regression.

At the owner's request, Crystal reboots its unchanged normal image to test
65 W charger recovery. It returns at 13% with no failed services, and USB
charging initially works. The owner then confirms the adapter still cycles
and returns to USB. The saved 0.5-second telemetry captures repeated attach
and detach, occasional Type-C PPS reports, and no usable charging input in
those brief PPS samples. This identifies negotiation as an investigation
lead, not a root cause or proof that PPS itself is responsible. After the
return to USB, the recorder sees stable input and about 488–492 mA entering
the battery, with a configured 500 mA charge limit. Its fixed-PD report must
not be misattributed as successful recovery on the 65 W adapter.

Camera stays closed for battery recovery, and the bounded charger recorder
is stopped after saving the trace. No charging limits or driver controls are
changed. Evidence uses the flat `crystal-charger-reboot-` prefix. The new boot
ID is `<runtime-boot-id>`; earlier process identities no
longer apply. Resume tap diagnostics after the battery has recovered.


## Tap-focus format regression — 2026-09-28

The owner completed a rear-camera tap, zoom and second tap on Chimera, then
closed Camera. Both taps reached Aperture and were rejected as having no valid
image mapping. Source and crop caps report 3992 × 3000 BGRx with pixel aspect
1/2147483647, while the scaled output is square-pixel 1400 × 1050. The focus
mapper consequently derives a zero-width image region; no request or square
is produced. The recordings contain status and caps only, no camera images.

A host regression through PipeWire's actual SPA-to-caps conversion and the
source negotiation intersection reproduces that exact fraction. The conversion
now retains explicit pixel aspect and supplies the raw-video square default
before downstream intersection. This agrees with [GStreamer's raw video format
contract](https://gstreamer.freedesktop.org/documentation/additional/design/mediatype-video-raw.html).
Missing, square, wide and tall cases pass; existing camera control, metadata
and lifecycle tests also pass. Aperture's square-pixel recording output remains
unchanged. Native build and physical focus acceptance are pending. Evidence:
`oneplus8-camera-focus-regression-*` and `oneplus8-camera-focus-par-*` in the
flat artifacts directory. Sluggish preview remains a separate measurement.

The roadmap also now includes motion stabilization at zoom and tracking the
selected subject rather than a fixed screen location, with explicit tracking-loss
feedback. These are requested future behavior, not implemented capabilities.


### Native correction trial

The native build passes all 58 PipeWire tests and all 28 Aperture plus 3 Camera
tests, including live fractional MP4 zoom. Existing headless X/Mesa warnings
and the previously recorded synthetic decoder-negotiation warning remain;
this is not a warning-free test claim. The host mapping and UI smoke tests also
pass. On Chimera, app `gjp6xx5y5f5cw6s4ci57bfszy0bx41zi` maps corrected plugin
`9nvwg562vimvykyc4ywnxaqb7yl4921q`. Both new store paths were verified. The app
was opened at 15:05 UTC on September 28 without switching the system or
restarting Phosh, WirePlumber or the phone. The owner has been asked to repeat
a rear tap at 1× and after zooming; physical acceptance is pending. Crystal
remains on its previous app, Camera closed, at 20% and charging on USB.

The earlier trace has roughly 20 streaming-thread caps reads per second near
both taps. This is a processing-rate proxy under debug logging, not a display
frame-rate measurement or resolution of the sluggishness report. See
`oneplus8-camera-focus-par-pacing.json`. Shared system candidates are building;
neither has been activated.


### Retained on both phones

The owner confirms Chimera now shows the square and focuses the selected
object at both 1× and zoom. Its native trace reports source PAR 1/1 and valid
sensor-region commands. Some attempts still report `Failed` confidence rather
than convergence, despite the owner's visible sharpening report. The geometry
regression is resolved; autofocus confidence and difficult-subject reliability
remain open rather than being silently counted as passed.

The audited systems are now retained: Chimera `jxs3x692fjidzsjdfh2akx240fm1cwsn`,
Crystal `0balpd75flkvr2fxzxv98gklmmkzix0i`. Fourteen new paths were verified on
Chimera and sixteen on Crystal. Both selected and running system profiles match;
there was no reboot or Phosh restart and no system or user services failed.
WirePlumber restarted to load the updated camera SPA package path; its GPU mode
and each phone's calibration are retained. The kernel, boot image, root policy,
fingerprint configuration, other applications and core audio service remain
unchanged. The existing Mobile NixOS boot-loader warning occurred during the
userspace switches; no new boot installation is claimed.

Crystal's Camera now maps the corrected provider and is ready for its own
untimed rear focus check. Its owner-selected Cellular off state remains disabled.
Battery is 22%, charging at about 496 mA on USB. Evidence: the shared systems
build/audit, per-device deploy records and Crystal open record under
`oneplus8-camera-focus-par-*`. No charging-driver experiment was performed.


### Crystal focus acceptance

Crystal's owner confirms that the square appears and the selected object
sharpens at both 1× and zoom. The live trace shows source PAR 1/1, valid
sensor-region requests and two `Focused` results, with one intervening
`Failed` confidence result. This closes the missing-square regression on
both phones while preserving the remaining confidence-tuning requirement.
The diagnostic Camera has exited and its source reached NULL; Crystal can
continue charging with no camera capture running. Evidence:
`oneplus8-camera-focus-par-crystal-acceptance.log`.


## GPU and CPU overlap — 2026-09-28

Four alternating, bounded native-camera runs on Chimera isolate processing
order. Each discards 180 frames in memory, with the first 20 excluded from
pacing calculations. Calibration, sensor mode (3992 × 3000), system, boot,
Phosh and WirePlumber are identical throughout the comparison.

| ISP order | Settled delivery, runs 1 / 2 | 95th-percentile sensor interval |
| --- | ---: | ---: |
| GPU completion, then CPU statistics | 19.38 / 19.30 fps | 66.56 / 66.52 ms |
| Submit GPU work, CPU statistics, then completion wait | 30.11 / 30.11 fps | 33.22 / 33.22 ms |

The change submits the draw with `glFlush()` before calculating independent
raw statistics. It retains the existing completion wait before releasing
imports or returning either buffer. The counted-resource test covers this
ordering across restarts and error paths. The source patch passes libcamera's
upstream style check after adding its sign-off and wrapping the commit message.
Source `67ad2e9` is code-identical to the measured `58fdc68`; Nix integration
is `a49ef515`. The rebuilt prototype is `660h9xdh1x8vm6ri2nx2kic368sf8v1f`.

These are headless source-delivery measurements, not display latency, image
quality or energy-efficiency qualification. All four runs finish normally;
no system or user services failed. Native tests pass, including the expected
injected EGL errors and memfd/DMA-sync diagnostic messages in the test harness.
Evidence: `oneplus8-camera-gpu-overlap-compare.json`, four run logs, native
checks and upstream style output in the flat artifacts directory.

At 15:26 UTC, Chimera's camera provider loaded the measured library through
an explicit runtime drop-in, with its current tuning and corrected GStreamer
plugin retained. WirePlumber restarted, while the system profile, boot and
Phosh remained unchanged. The owner confirms smoother preview, working
front/rear switching, zoom, focus, normal colors, photos and video.

The final native builds passed, including 58 PipeWire tests, 28 Aperture tests
and 3 Snapshot UI tests. The existing headless font/display diagnostics and
synthetic decoder negotiation warning remain in the retained logs; passing
tests are not a claim of warning-free output. The clean canonical checkout
resolves the same release outputs as the development build.

Both final systems are retained after userspace activation: Chimera
`h68icyk8wlqcfwaiy9minr8x8gnnpnxj` and Crystal
`n88649bp5y8minzbj716ns9sdj6cpmmd`. Both load libcamera
`fkgz1s4b64ll18bcng5fnzq334ma8v84` and camera provider
`bja8iizsvlfs74924flf2hpgbvi3sl4s`; Camera is
`g81swl1krpn73kyb4dwgdi4323a92nhy`. Running and selected systems agree. The
temporary Chimera drop-in is removed, both current-system GC roots are updated,
and redundant staging/prototype roots are removed. Neither phone rebooted or
restarted Phosh, and neither has failed system or user services. Boot artifacts,
root policy, fingerprint configuration, calibration, other apps and core audio
configuration match the protected baseline. The existing Mobile NixOS
boot-loader warning is unchanged; this was a userspace release.

Crystal's final Camera process maps the new GStreamer provider. Its owner
confirms smoother preview, front/rear switching, zoom/focus, normal colors,
photos and video, closing this shared performance update's physical check. USB charging is stable at 31% and about 494 mA.
Both phones retain full-resolution/high-quality photos, the 30-second background
timeout and disabled hardware encoding. Crystal's owner confirms intentionally enabling Cellular during this session.
The connected modem is expected; do not treat the earlier disabled observation
as evidence of a configuration-switch regression. Evidence: `oneplus8-camera-gpu-overlap-*`
build, audit, deployment, open and final-health records in the flat artifacts
directory. The broader camera quality matrix remains open.

### Detail and digital zoom expectations

The regular OnePlus 8 has main, ultrawide and macro rear cameras, without a
telephoto camera. The enabled main-camera zoom crops the image; autofocus
changes the focus distance, not optical magnification. See the manufacturer's
[camera overview](https://www.oneplus.com/us/8).

The current rear output is 3992 × 3000 (about 12 MP). A 3× crop uses roughly
1331 × 1000 source pixels before resizing. Enlarging that crop cannot recover
text strokes absent from the captured image. Twelve inches is not a fixed
readability limit: text size, contrast, light, hand motion, lens focus and image
processing all matter. Qualify detail using a saved full-resolution 1× photo
and its crop alongside the zoomed capture, rather than judging only the live
preview. Current results do not establish the hardware's maximum detail.

## Recording resolution and frame-rate controls

Snapshot source `fd8d302` and Nix integration `51f46f47` add Video Resolution
and Frame Rate to the native preferences dialog. The recording branch scales
and drops frames independently of preview and full-resolution still capture.
Choices retain the full field of view, avoid upscaling, and use even dimensions
within 1920 × 1080. The menu displays actual dimensions, not a 16:9 label for a
4:3 output. These are output sizes, not additional sensor readout modes.

Available rates are 15, 24, 25 and 30 fps, limited by the selected source's
advertised maximum. Automatic preserves the existing selection policy.
Lower rates drop frames rather than duplicating them; low light or processing
load can still lower the delivered rate. Settings persist across restarts and
camera switching, with an unavailable choice temporarily falling back to
Automatic. Changes apply at the next recording, and selectors are disabled
while recording. Hardware encoding remains disabled.

The initial host test failed on the absent video-resolution property. The
implementation then passed 30 Aperture tests and 3 UI tests on both the host
and native ARM build. Coverage includes aspect preservation, even output
sizes, source-rate limits, real 30 to 15 fps conversion, selected MP4 size/rate,
zoom during recording, unchanged active settings, and preference persistence.
The native run retains existing headless display diagnostics and synthetic
OpenH264 discovery negotiation errors; passing assertions are not a claim of
warning-free output or real-phone playback acceptance.

Canonical master and the development checkout resolve identical outputs:
Snapshot `7li95vk8df96m4vfilwx07v9d30asfx6`, Chimera
`xqvvaisjs6cx80wa5l1avsmcams64dw1`, and Crystal
`4fg3gljs97n7125zhrhaq1n638g0rfs0`. All three build from clean canonical
master. The audit preserves boot artifacts, root policy, fingerprints, audio,
calibration and other apps. Chimera has retained its new system and opened the
new app without rebooting or restarting Phosh or WirePlumber; no system or
user services failed. Crystal remains on the accepted GPU-overlap release,
charging steadily over USB at 36%. Its video-controls candidate is built and
rooted locally, awaiting Chimera's physical check before promotion.

Chimera's requested check is a short rear video at a smaller size and 15 fps,
then another at the largest size and 30 fps, including live zoom and playback
with sound. This is pending; no physical frame-rate guarantee is claimed.
Evidence uses the `oneplus8-camera-video-modes-` prefix in the flat artifacts
directory.

## Large-pinch recording stall and accelerator priorities — 2026-09-28

The owner confirms both video resolution/rate selections save and play with
sound, but reports temporary freezes in preview and captured video during
large pinch gestures. This is not complete acceptance of live recording;
Crystal retains its previous accepted release pending a fix.

A bounded rear crop/scale/OpenH264 comparison does not reproduce a long
freeze. A GPU shader with fixed output geometry is slower than the CPU path
on this test because the complete path includes buffer transfers. A full
headless camerabin probe also completes while zooming. Repeated UI-side
zoom calls cause redundant zero-crop reconfiguration, but did not reproduce
the freeze in that probe. Do not call that observation the root cause.
The standalone camerabin harness has a startup frame gap and can emit a
shutdown not-negotiated warning; it is not an exact replica of GTK delivery.

See [the accelerator investigation](acceleration.md) for measured results,
the requested GPU optimization priorities, DSP/NPU feasibility and the
separate video-engine leads. Camera's actual recording path needs a trace
from the owner's gesture. The timing hook reads timestamps and call durations
only, with no pixel mapping or extra camera recordings. Host and native
synthetic smoke checks must pass before opening the unchanged app with it.
Evidence prefixes: `oneplus8-camera-zoom-pacing-`,
`oneplus8-camera-record-pacing-` and `oneplus8-camera-pinch-trace-`.

## Non-increasing source timestamps break MP4 — 2026-09-28

Both live reproductions ended in Camera process abort, not a device reset.
The detailed trace identifies non-increasing PTS from PipeWire, repeated
PTS at the encoder, and a missing PTS after H.264 parsing. MP4 rejects the
encoded frame. Recording dimensions remain fixed throughout the zoom.

The source-side timestamp guard and two regression tests are described in
[the accelerator investigation](acceleration.md). The initial regression is
RED without the guard; all 35 tests pass on both host and ARM. The correction
is retained on Chimera as `rg297qijx08x68h9l9fq2vmnjvpxc7wg`, with app
`a7j1mnnmpyikky0d8zdblz13irmkb0hm`. No reboot or Phosh/WirePlumber restart
was needed, and service checks pass. The owner confirms recording
finalization now works, but pauses and pixel artifacts remain. The next trace
identifies preview QoS dropping recording
frames at the shared crop; preview feedback isolation now passes all 37
host and ARM tests and is retained on Chimera without a reboot. See the
accelerator investigation for the partial acceptance
and remaining source/pixel questions. Crystal retains the qualified
GPU-overlap release; the shared candidate is built, audited and rooted but
not deployed. No hardware encoder or extra GPU processing is enabled by
this change.

The follow-up recording/playback check reports brief pauses without visible
corruption. The first favorable comparison had covered preview only and
must not be counted as a recording test. Three actual clips now have valid,
increasing video timestamps and continuous AAC timing, but retain gaps up to
299 ms that originate at the raw source. Bounded controls reproduce these
gaps with slower downstream processing; only the application trace exhibits
the additional replay of old frame groups. A packed GPU readback prototype
improves on three-plane readback but remains slower than the CPU path. See
[the measured comparison and source controls](acceleration.md) for evidence
and the remaining buffer-handling investigation.


### Shared GPU buffer synchronization — 2026-09-28

The next crop/scale prototype exposed a missing GL completion request in
GStreamer. Its standalone regression fails before the correction and passes
on Chimera afterward; all 180 synthetic output buffers then carry completion
metadata, and four retained buffers remain unchanged without a forced `glFinish()`. This is a correction to the experimental processing path, not a proven
cause of the deployed app's old-frame replay. Correctly synchronized GPU
processing remains slower than CPU crop/scale in the bounded comparison
(66.67 ms versus 39.64 ms per frame during zoom). The library patch and Nix
regression are retained under `pkgs/gstreamer-patches`; neither phone's app
or system is changed. See `acceleration.md` for measurements and evidence.

The follow-up prototype now overlaps GPU rendering with CPU conversion and
encoding through a bounded queue. A separate pool-reuse regression identified
an advertised buffer size smaller than its padded video layout; correcting
that size fixes the diagnostic copy crash. Synthetic pixel checks also caught
missing aspect-ratio borders in the zoom shader. All six corrected geometry
cases, including native-resolution output, now pass, and retained buffers
remain stable through 180 frames. Live timing varies from roughly 34 to 42 ms
per frame during zoom across separate runs, so no sustained 30 fps or app
acceptance is claimed. Both phones retain their working packages. Before
integration, the GPU source must preserve negotiated still/video sizes and
provide its actual crop/scale geometry to focus mapping. Full measurements
and the reproducible artifact manifests are in `acceleration.md`.

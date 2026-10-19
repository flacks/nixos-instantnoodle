# OnePlus 8 Venus investigation

The restart correction has passed repeated hardware recordings on Chimera,
including normal-app rear/front capture and playback. Both phones now have
the shared persistent hardware Camera profile. Crystal's consecutive-recording
regression and normal-app visual/audio checks pass. GPU image processing is
independent of the Venus video engine.
Hardware decoding remains disabled in Camera.

`mobile.oneplus8.camera.hardwareEncoding.enable` adds the qualified Venus and
GPU NV12 launcher flags, defaults Hardware Video Encoding on, and allows the
user to select software encoding. The `chimera-camera-hardware-*` and
`crystal-camera-hardware-*` Hydra outputs pair that setting with the corrected
kernel. Enabling the option alone does not supply the required kernel fixes.
Profiles without it retain the disabled, locked hardware preference.

Both hardware profiles reuse the tested application binary and the restart
candidate's exact kernel and boot image. Their build audit checks the actual
dconf defaults and writability, desktop activation wrapper, camera providers,
fingerprint services and boot policy. Chimera was activated without restarting
Phosh or rebooting; Crystal required one kernel reboot.

Crystal decodes all 280 and 283 frames from two consecutive 30 fps clips,
without a kernel codec fault or reset. Camera releases and the encoder returns
to runtime suspend. Its production kernel lacks kprobes, so qualification uses
the kernel journal and runtime state. The existing synthetic capture fixture
also passes on Chimera with GPU NV12 and software encoding, covering zoom,
stills, selected video modes and saved H.264/VP8 decoding.

The owner also confirms Crystal's normal rear/front recordings, playback and
photo capture. All four saved clips decode completely: 2,003 video frames and
microphone audio, without a new codec fault or reset. Their largest timestamp
gap is about 565 ms; source pacing and the sluggish front recording preview
remain performance work. A preview-only scheduling comparison is open on
Chimera: its sink's normal 5 ms lateness deadline can discard arriving frames.
The temporary comparison disables that sink's clock synchronization while
preserving recording timestamps and the installed profile. Its visual result
is pending; no corresponding production change has been made.

## Basis

The running 7.1.9 kernel lacks the low-IOVA restriction proposed by Qualcomm.
Its non-pixel stream cannot address the first 600 MiB. The upstream v2 patch
reserves that virtual address range without allocating physical RAM. It is
retained unchanged, including author, reviews and sign-off:

- [Venus patch v2](https://lore.kernel.org/all/20260818-reserve_iova_in_driver-v2-2-5005a1154408@oss.qualcomm.com/)
- [Series and discussion](https://patchew.org/linux/20260818-reserve._5Fiova._5Fin._5Fdriver-v2-0-5005a1154408@oss.qualcomm.com/)

This patch is a candidate, not a demonstrated cause or cure for the previous
phone reset. The older 720p30 encoder test also used H.264 level 1, which is
invalid for that stream. Both issues must be addressed before qualification.

The `msi` region shown in this phone's IOMMU sysfs is `IOMMU_RESV_SW_MSI` in
the ARM SMMU driver. DMA-IOMMU deliberately skips reserving that software MSI
window. Its presence alone does not prove a conflict with this reservation.

## Build and verification

- `hydraJobs.oneplus8-venus-iova-tests` compiles the actual patched reservation
  functions with fault-injecting DMA stubs. Its 504 cases cover 4/16/64 KiB
  pages, successful coverage, every allocation failure, unexpected address or
  size, exact cleanup, and restoration of the previous DMA limit. ASan and
  UBSan are enabled. This does not test the real IOMMU allocator or firmware.
- `hydraJobs.chimera-venus-iova-modules` builds all three Venus modules against
  the exact camera kernel. It requires ccache, unchanged kernel configuration
  and real kernel exports. Unchanged V4L2 dependencies are rebuilt for modpost
  exports and compared with the originals; they are not installed.
- `hydraJobs.oneplus8-venus-encoder-host` and
  `hydraJobs.chimera-venus-encoder-smoke` build the same bounded synthetic test.
  `--software` excludes V4L2 even from registry scanning. `--hardware
  /dev/videoN` explicitly uses the selected Venus device. Both request 720p30
  at level 3.1 by default, decode all 30 frames in software, check
  dimensions/timestamps and EOS, then release the pipeline. The optional
  `--width`, `--height`, `--rate` and `--frames` arguments cover larger modes
  and up to 20 seconds. Level 4 is selected when level 3.1 cannot represent
  the requested macroblock size/rate. Invalid dimensions, rates and durations
  fail before GStreamer or device discovery. No media files are written by
  default. `--bitstream PATH` exclusively creates a bounded (32 MiB) generated
  Annex B stream for independent decoding; it never opens a camera or microphone.
  `--high-profile` requests hardware High profile with explicit CABAC. The
  caller must also impose a process deadline around driver shutdown.

The native modules built on Ideal using
`CC=/nix/store/ka9hvds01ylkwsyis9mv8xbdfisv0880-ccache-links-wrapper-4.13.6/bin/cc`
with `/var/cache/ccache`. Modpost passed; vermagic and dependencies match the
running kernel. The synthetic software control passed on the host and Chimera.

## Live replacement result, 2026-09-29

No client held either codec node, and the encoder/decoder module reference
counts were zero. Removing the original core nevertheless hit its
`pm_runtime_get_sync()` warning. Candidate probe then failed with `-EINVAL`.
The encoder test was not started.

Original modules restored the codec nodes, but reinitialization also produced
an SMMU fault at IOVA zero, a reset failure and runtime PM underflows. Chimera
was rebooted into its unchanged accepted image. SSH, Phosh and the codec nodes
returned with no failed services or corresponding fresh startup faults.

This rules out live replacement as the current qualification path. It does
not establish whether the reservation itself works on this handset. Use the
isolated `chimera-venus-iova-{kernel,system,boot}` outputs for a fresh driver
start. They inherit the accepted GPU camera configuration and leave the normal
Chimera/Crystal outputs unchanged. A USB recovery connection and boot-image
audit precede deployment; no hardware-encoding preference is enabled by them.

The ADB implementation in use can return host status zero even when its shell
command fails. Require explicit result markers and observed driver binding;
do not treat ADB transport success as module-probe success. The original core
can also autoload its children: verify loaded identities before an explicit
child load, rather than treating `EEXIST` as an absent device.

Evidence is flat under `<artifact-directory>`, using
`oneplus8-camera-venus-*` and `oneplus8-venus-iova-upstream-v2.*`. No fingerprint
records, modem preferences or Crystal system state were changed.

Checkpatch finds no errors in the upstream patch. Its warnings are an unknown
historical Fixes commit in the partial source tree and a false cast-spacing
check on `BITS_PER_TYPE(dma_addr_t) + 1`; the mail's diff is preserved.

## Fresh-image tests, 2026-09-29

The isolated candidate boot image passed its audit and full boot-partition
readback. DT, configuration, encrypted-root policy and Camera are unchanged.
The first 720p30 hardware run encoded and software-decoded all 30 frames at
level 3.1, reached EOS, cleaned up, and subsequently entered runtime suspend.
No codec reset or IOMMU fault accompanied that run. This proves one complete
encode, not reliable reuse or the cause of the earlier device reset.

The original fixture tried to write GStreamer's read-only `device` property.
It now reads and verifies the factory's selected device before starting the
pipeline. The corrected host software control and native ARM build pass.

The next hardware run, on the same boot, successfully started streaming but
delivered only three frames. After the stall the device entered runtime suspend;
cleanup then timed out in `hfi_core_resume()` with `-ETIMEDOUT`, followed by
encoder PM usage underflows. The reset error is later than the missing frames
and must not be presented as the proven original cause. The remaining planned
cycles were not run. A same-image reboot cleared the failed runtime state.

After several hours idle on that fresh boot, a more detailed buffer trace failed
earlier: GStreamer's device discovery could not resume HFI. No session or frame
submission occurred; buffer allocation subsequently returned `EBUSY`. Both
failures are retained separately in `oneplus8-camera-venus-{lifecycle,buffers}*`.
Future return probes use `s32` for the driver's `int` result; the older `s64`
trace renders `-110` as the zero-extended value `4294967186` on AArch64.

The bounded PM discriminator passed five consecutive encodes while holding
codec runtime power on: 150 frames decoded, five complete session teardowns,
and no failed HFI operation or kernel codec fault. Automatic PM was restored
and the codec suspended successfully. This implicates power-state transitions
but does not yet distinguish host power votes from firmware recovery. An
earlier setup-only attempt lacked `sleep` in the transient unit's PATH; its
EXIT trap restored PM without starting an encode. The corrected runner uses
an absolute executable path and verifies cleanup separately.

## Missing upstream power description

The 7.1.9 driver contains MMCX power-domain support, but both its source DTS
and the running tree still list only `venus`, `vcodec0`, and `mx`. Their codec
OPPs retain 720/1014/1098/1332 MHz. Two merged upstream fixes are absent:

- [`d5c8efda722e`](https://github.com/torvalds/linux/commit/d5c8efda722eb1f67cfe299b71f13dab93746934)
  adds MMCX and the corresponding MX/MMCX performance votes.
- [`68ea007df929`](https://github.com/torvalds/linux/commit/68ea007df9293fcb29d38219d73094bbf4b59673)
  corrects the OPPs to 240/338/366/444 MHz, because the selected codec clock
  is divided by three relative to the source clock used by the old table.

Both patches are retained byte-for-byte from upstream, including authorship,
review and sign-off. `hydraJobs.oneplus8-venus-power-tests` applies them with
zero fuzz, preprocesses and compiles the SM8250 tree, and checks both power
domains and every performance vote in the resulting DTB. It passes. Checkpatch
reports no patch errors; the existing historical Fixes reference and missing
Closes trailer produce warnings in this standalone checkout.

The isolated `chimera-venus-power-{kernel,system,boot}` outputs build the exact
candidate with these DTS fixes, using native persistent ccache. The image audit
passed: all non-Venus DT properties, kernel configuration, encrypted-root
policy and Camera are preserved. The decompressed kernel differs only in its
embedded Nix output path and two GNU build IDs. Boot-partition direct readback
passed, and Chimera retains this image. Crystal is unchanged.

## Power candidate results, 2026-09-29

With automatic runtime PM, five separate 720p30 encodes passed, including
runtime suspension between each. Two more passed after a traced idle interval
of 256.46 seconds. Two ten-second 1920x1080@30 runs decoded all 600 frames, and
1440x1080@30 decoded all 150 requested frames. These runs have no HFI failure,
codec reset or IOMMU fault. GStreamer's existing format-probing and buffer-pool
warnings remain; this is not a warning-free stack or complete qualification.

The wider matrix exposed separate limits:

- Both 1440x1080@15 and 1920x1080@15 reach EOS but decode only 60 of 150
  frames. Starting around four seconds, OpenH264 2.6.0 reports error 459800.
  Its source identifies this as macroblock-level `ERR_INFO_CAVLC_INVALID_LEVEL`.
  The same landscape dimensions pass at 30 fps. No kernel codec error occurs,
  and automatic runtime suspension still works. Save a bounded synthetic
  bitstream and compare an independent decoder before attributing this to the
  encoder, decoder, or transport. No user media is needed.
- Raw 1080x1920@30 produces no frames and triggers a firmware assertion in
  `venus_venc_fw_utils.c:146` from `VIDEO.VPU.1.0-00103-PROD-1`. Driver recovery
  initially fails twice, then completes. A subsequent 720p30 encode passes
  and the codec suspends normally on the same boot. No phone reboot was
  needed. Camera's current orientation-metadata approach is retained.

In total, eleven passing sessions decode 990 synthetic frames. The failing
15 fps and portrait sessions are separate evidence, not included in that
count. The extended client passes nine host mode/invalid-request checks and
builds natively on Ideal. Evidence uses `oneplus8-camera-venus-power-*` and
`oneplus8-camera-venus-modes-*` in the flat artifact directory.

A late rfkill startup timeout stopped one preflight before any codec access.
Restarting that service succeeded with Bluetooth blocked and Wi-Fi unblocked,
unchanged from before the restart. Cellular registration subsequently
recovered on its own; interface-bound IPv4 and IPv6 HTTP checks both passed.

Hardware encoding remains disabled in Camera. The 15 fps rejection is resolved
by the profile selection below. Before enabling it, bound supported dimensions,
select a valid H.264 level and bitrate in the app, and test the real
GPU-to-NV12 recording path.
The power fixes improve the observed idle/reopen failures, but they do not
establish the cause of every earlier reset or qualify prolonged use. No
always-on codec policy is proposed.

## Baseline conformance and High/CABAC, 2026-09-29

The bounded 1920x1080@15 capture contains all 150 encoded packets. FFmpeg's
native decoder accepts all 150 with `-xerror -err_detect explode`, while the
same OpenH264 2.6.0 used by Camera decodes only 60. An instrumented build of
that exact OpenH264 tag retains its rejection and reports `level_prefix=16`,
`suffix_length=0`, in CAVLC coefficient decoding. The SPS advertises Baseline
(`profile_idc=66`). H.264 Annex A.2.1 requires `level_prefix <= 15` for Baseline.
This is nonconforming Baseline output, not evidence of a missing hardware
frame or a power failure. A more permissive decoder would hide the defect.

Frame 60 is a non-IDR intra frame at low QP. Decoder keyframe requests explain
the repeated IDRs thereafter; the roughly 900 KiB file is not a steady-state
bitrate measurement. The precise firmware cause of the invalid coefficient
remains unknown. Do not modify OpenH264 to accept invalid Baseline output.

Explicit High profile and CABAC pass 1920x1080@15 (150 frames), two separate
1440x1080@15 sessions (300 frames), and two separate 1920x1080@30 sessions
(600 frames). Every run reaches EOS and runtime suspend without kernel codec
errors. The independent strict FFmpeg decode of the High 15 fps file passes;
SPS/PPS inspection confirms High, level 4, and CABAC. This resolves the tested
profile failure; it does not yet qualify the complete camera application.

Evidence: `oneplus8-camera-venus-bitstream-*`, `*-openh264-diagnostic.log`,
`*-high-1080p15*`, `*-high-rear1080p15*`, and `*-high-1080p30*`. These files
contain generated pixels only. Raw H.264 demuxer frame-rate guesses are not
an MP4 timestamp check; actual application recording remains a separate test.

Primary references:

- [ITU-T H.264](https://www.itu.int/rec/T-REC-H.264), Annex A.2.1.
- [OpenH264 2.6.0 CAVLC decoder](https://github.com/cisco/openh264/blob/v2.6.0/codec/decoder/core/src/parse_mb_syn_cavlc.cpp),
  `MAX_LEVEL_PREFIX` and `CavlcGetLevelVal`.

The opt-in `venus-recording.patch` adds the app's explicit bitrate, level 4,
and strict High/CABAC policy behind `APERTURE_VENUS_ENCODING=1`; normal packages
do not set that flag. Software encoding remains selected when disabled or when
the hardware factory is absent. Its ignored `venus_gpu_recording` device fixture
exercises
Camera's actual GPU source, encodebin, generated audio, MP4 finalization,
zoom and OpenH264 playback. `camera-gpu-tests` still excludes V4L2 discovery;
`camera-venus-tests` is a separate, explicitly invoked diagnostic entry point.
The app candidate must pass this boundary before any normal preference change.

The initial app candidate retains GPU I420 output and lets encodebin interleave
it to NV12 for Venus. That conversion is still on the CPU. Direct GPU NV12
requires extending `aperture-linear-dma.c`: its current pool accepts only RGBA
or three-plane I420 and uses one plane format/bytes-per-pixel policy. NV12
needs distinct luma and interleaved chroma plane layouts and matching geometry,
color and lifecycle checks. Do not describe the initial candidate as an
entirely GPU-to-encoder path without this remaining transfer cost.

## Application profile negotiation

Both native builds pass 35 Aperture and three UI tests; the hardware fixture
is explicitly ignored during package checks. Existing synthetic `src-videoconvert`
negotiation warnings remain. The first device test inspected output caps too
early; the fixture now waits for encoder negotiation, releases pipelines on
assertion failure, and requires every parsed MP4 frame to decode.

The corrected fixture exposed a real negotiation failure: a profile list
containing High and constrained-baseline was fixated to constrained-baseline
by V4L2. Combining that profile with the explicit CABAC control is invalid.
Firmware asserted in `venus_venc_host_driver.c:4198:a7483` during STREAMON,
before useful recording. HFI recovery initially failed twice, then completed.
A separate correct High/CABAC 720p30 recovery run decoded all 30 frames and
returned to runtime suspend on the same boot, with no further kernel error.
No phone reboot or normal app change was needed.

The app candidate now requires High when the qualified Venus path is enabled;
it must not offer Baseline as an alternative under CABAC. The software-only
caps-list check passed 30 frames, but it did not predict hardware fixation.
This distinction is retained in `*-profile-fallback.*`, `*-app-high-ready.*`
and `*-app-recovery.*`. The strict-High application recording result is recorded
below. A driver-side follow-up should reject incompatible profile/entropy
controls before firmware submission rather than permitting a fatal assertion.

The current driver stores profile and entropy independently in
`venc_op_s_ctrl()`. `venc_set_properties()` submits them during both initial
buffer setup and stream start without checking their combination. A narrow
validation before its first firmware-facing operation can cover both paths
while permitting applications to set individual controls in either order.
That follow-up is documented but is not part of the running kernel yet.

## Complete generated Camera recordings

The strict-High package passes the same 38 native package tests. Camera's
actual GPU source, encodebin, NV12 handoff, generated audio and MP4 recording
complete at 1920x1080 with live zoom. At 15 fps all 148 encoded frames decode
(9.8667 seconds); at 30 fps all 268 decode (9.5203 seconds). Packet and decoded
frame counts match, timestamps increase and no decoded frame is marked corrupt.
The selected encoder is the verified Venus device, High/level 4/CABAC with
6 Mbps requested bitrate. The codec returns to runtime suspend and no kernel
codec fault or failed service is recorded.

This is not yet color qualification: the handoff fixates NV12 to BT.601,
although GPU I420 has the ISP's sRGB transfer with a BT.709 matrix. The next
candidate shares the source color policy with recording caps and checks both
encoder input and saved MP4 color metadata. Full-frame decoding succeeds,
but the Discoverer probe also logs an OpenH264 downstream-negotiation error;
retain that distinction rather than describing the test as warning-free.
Evidence: `oneplus8-camera-venus-app-high-only.*`. No camera or microphone was
opened, and the normal Camera package/preferences were not changed.


### Encoder color boundary and test geometry

The raw recording caps alone do not constrain encodebin's final converter.
An `EncodingVideoProfile` raw-input restriction preserves `2:3:7:1` at the
actual NV12 encoder input and in MP4: limited range, BT.709 matrix and sRGB
transfer. A small diagnostic hook proved the boundary first; the permanent
app then passes the same color assertions without that hook. Its 15 fps
recording decodes all 147 frames. Package checks pass 35 Aperture and three
UI tests; existing Discoverer negotiation diagnostics remain.

The initial color-correct 30 fps fixture falls below its unchanged minimum
frame-count assertion: 190–216 frames across repeat runs. A status-only pad
trace identifies two costs. The fixture requests a 640 × 360 preview, causing
CPU enlargement back to 1920 × 1080 in the recording filter, unlike Camera's
normal full working-size preview. The final I420-to-NV12 conversion also
consumes about 25 ms per frame in that trace. The fixture is being corrected
to use the application's 1080p working size; this must pass before claiming
30 fps qualification. No kernel fault or failed service occurs, and the
codec returns to runtime suspend on the same boot. Evidence:
`*-app-restriction-probe.*`, `*-app-restriction-repeat.*`, `*-app-pacing.*`,
and `*-app-restriction.*`. These recordings use generated video/audio only.


The corrected 1080p-working-size fixture builds natively (35 Aperture and
three UI tests pass) and fully decodes 145 frames at 15 fps, preserving input
and saved-MP4 color metadata. At 30 fps it decodes 229 frames before failing
the unchanged minimum of 240; complete 30 fps qualification remains open.
No diagnostic hooks were present. Runtime suspension, unchanged boot identity,
no kernel codec errors and no failed services are confirmed in
`oneplus8-camera-venus-app-native-size.json`.

A real-camera trial may now use the independently passing **15 fps** segment,
with private temporary settings and no generation switch. This does not turn
the failed 30 fps receipt into a pass. Direct GPU NV12 and the actual-camera
picture/audio/capture checks remain the next milestones; normal hardware
encoding defaults are still locked off on both handsets.


## First physical hardware-encoding acceptance

The owner confirms rear and front video, zoom, playback, colors, sound and
photo capture work in the 15 fps trial. Logs identify both real camera
sources and two Venus `v4l2h264enc` output-pool sessions; hardware encoding
was selected. The codec returns to runtime suspend with no kernel codec
fault or failed service, on the same retained boot. This is functional
acceptance at the requested 15 fps setting, not a measured frame-rate or
30 fps performance result.

V4L2 probing/pool warnings, audio source skipped-segment warnings, two
pending preview-frame warnings and source-reconfiguration negotiation
warnings remain in the retained log. Do not describe the run as warning-free.
Evidence: `oneplus8-camera-venus-app-uat.{json,log}` and `*-uat-kernel.log`.
The accepted trial remains open with private settings; no generation switch,
reboot, Crystal change or storage resize was made. Keep the normal hardware
preference locked off until wider performance and both-handset qualification.

## GPU NV12 boundary prototype

The adapter now supports two-plane NV12 with R8 luma and GR88 interleaved
chroma textures. Per-plane pixel strides drive alignment and extent checks;
full GBM backing sizes, synchronization and ownership protections remain.
The old adapter passed every RGBA/I420 allocation case and rejected the new
NV12 cases. With the extension, all 42 layout cases (three formats, seven
sizes, cached and uncached) import successfully. Synthetic GPU I420/NV12
frames match the independent CPU color oracle within two channel levels;
all 192 frames pass, held output remains unchanged and all eight source
buffers return. GL synchronization and input-lifetime checks also pass,
without warning/error diagnostics. Fourteen cached/uncached negative cases
also reject undersized NV12 chroma strides. Evidence: `*-nv12-bounds-*`,
`oneplus8-camera-nv12-red-*`,
`*-nv12-allocation-*` and `*-nv12-pixels-*`.

The app integration is separately opt-in through `APERTURE_GL_NV12=1` along
with the existing GPU YUV flag. It keeps NV12 through the recording filter
and verifies the source format/working size in the hardware fixture. This
candidate passes 35 Aperture and three UI package tests, plus the on-device
software GPU capture/focus integration. The generated hardware recording
verifies NV12 directly at both source and encoder, with the expected color
metadata: all 144 frames decode at 15 fps. At 30 fps, 225 frames decode but
the unchanged minimum of 240 still fails. The codec returns to runtime
suspend, with no kernel codec fault or failed service and the same boot.
Evidence: `*-app-nv12.json` and `*-nv12-software-gpu-check.log`. Existing
Discoverer negotiation diagnostics remain. No performance gain or physical
NV12 camera acceptance is claimed; normal defaults remain unchanged. Venus
may still copy NV12 into its own buffers, so this is GPU color-layout
conversion, not a demonstrated zero-copy path.


### Generated-source timing isolation

Bounded pad checkpoints show the remaining delay before GPU delivery. With
180 generated 1080p BGRx buffers and no GPU/encoder, the moving-ball source
consumes 2.017 CPU seconds, compared with 0.677 seconds for SMPTE bars. The
ball implementation blends every pixel; bars fill most regions directly.
In the full GPU pipeline the source is more expensive still. This is a
synthetic-source cost, not a measured real-sensor frame-rate limit.

A constructor hook changes only the generated pattern, reads the selection
back, and repeats the same color, zoom, audio, full-decoding and frame-count
assertions. SMPTE passes 146 frames at 15 fps and 286 frames at 30 fps, with
no codec kernel fault or failed service and normal runtime suspension.
Evidence: `*-source-cost.json` and `*-app-nv12-smpte.json`. Two earlier
attempts did not apply the pattern change; `*-source-control.json` and
`*-source-matched.json` are not valid comparisons. No hooked run qualifies
an application for the physical trial.

The permanent fixture now uses horizontally moving SMPTE bars, including
changing noise. The unchanged minimum frame count is supplemented by a
500 ms bound between the final video frame and overall recording duration,
so a slow source cannot hide a frozen video tail behind continuing audio.
The native build passes 35 Aperture and three UI tests. With no diagnostic
hook, the device fixture passes at both rates: all 144 frames decode over
9.6 seconds at 15 fps, and all 285 frames over 9.5 seconds at 30 fps. Both
streams retain the expected color metadata and pass the timing bound. The
codec returns to runtime suspend, with no kernel codec fault or failed
service and an unchanged boot. Evidence: `*-app-moving-build.json` and
`*-app-moving.json`. This qualifies the generated 1080p GPU-to-Venus path;
actual front/rear capture with NV12 at 30 fps still needs owner acceptance.


### NV12 preview import failure

The owner rejected the first 30 fps real-camera NV12 trial: the rear scene
was recognizable but the live preview was predominantly green and pink.
The report concerns live preview, not a demonstrated saved-video failure.
The trial was closed without a reboot or system change. Logs show GTK's
DmabufTextureBuilder consuming NV12 directly at 1400 × 1050.

A synthetic test reproduces the failure independently of cameras and Venus:
CPU reads of the GPU-produced NV12 pass the existing two-level color oracle,
but GTK's GL_TEXTURE_EXTERNAL_OES import gives a maximum channel error of
190 and a mean error of 72.98. I420 through the same display test gives 9
and 3.57, respectively. This localizes the fault to the direct display-import
path; the exact GTK/Mesa ownership of the defect is not yet established.
No sensor calibration was changed.

Importing Y and UV independently with glupload constrained to NV12 GLMemory,
then converting to RGBA with glcolorconvert, removes the large errors at
1400 × 1050 and 1440 × 1080. Both formats finish 24 generated frames per size,
with stable held buffers and all source buffers returned. The experiment
retains two eglDestroyImage cleanup warnings; it is not warning-free.
Evidence: `oneplus8-camera-venus-nv12-physical-failure.*`,
`*-nv12-preview-diagnostic.log`, `oneplus8-camera-nv12-display-import-result.json`
and `*-nv12-display-split-result.json` in the flat artifact directory.

The app correction applies this GPU conversion only to its opt-in NV12
preview when a GL display context is available. The recording branch keeps
NV12. The `nv12_preview_colors` device regression exercises the production
preview bin with all seven SMPTE color bars at three padded frame sizes.
Physical front/rear preview and recording acceptance are still required.


The exact package passes 35 ordinary Aperture tests and three UI tests.
On Chimera, `nv12_preview_colors` passes at 1400 × 1050, 1440 × 1080 and
2320 × 1748 with maximum channel error 1. The full software capture/focus
fixture also passes with the GL renderer selected. Existing negotiation and
Discoverer warnings remain; neither run is presented as warning-free.
The unhooked hardware fixture fully decodes 145 frames at 15 fps and 283 at
30 fps, preserving NV12 input and MP4 color metadata. Runtime suspension,
unchanged boot, no failed services and no kernel codec errors are verified.

The legacy USB transport merges stdout and stderr, so its initial wrapper
missed PASS markers despite the fixture returning zero. The corrected
combined-stream assertions and fresh device readback pass without repeating
the encoding test. The original receipt is preserved beside
`oneplus8-camera-venus-nv12-preview-verified.json`. Build and color/capture
regressions use `oneplus8-camera-nv12-preview-*` artifacts.


## Real-camera recording reset — September 29, 2026

The owner confirms the corrected NV12 preview no longer has the strong
green/pink corruption. A slight green tint predates this trial and remains a
separate quality issue. Rear recording plus zoom then resets Chimera. This
fails physical 30 fps acceptance; the hardware path remains opt-in and Crystal
has not received it.

The previous journal ends just after Venus starts streaming at 18:09:41 UTC.
Boot identity changes from `<runtime-boot-id>` to
`<runtime-boot-id>`. The archived console has no new panic
or GPU/IOMMU/codec fault at the reset. Its two Venus firmware assertions are
from earlier experiments on that boot, not this event. The separate dmesg
pstore still contains the old init panic at 87 seconds. Reset cause remains
unproven; neither software success nor the stale panic explains it. Evidence
is saved flat under `oneplus8-camera-nv12-recording-reset-*`.

SDX55 subsequently enters Sahara memory-debug mode (HELLO mode 2); three
modem services fail. One normal reboot of the unchanged system restores the
modem, no failed services, and cellular IPv4/IPv6 HTTP 204. Recovered boot:
`<runtime-boot-id>`. No image, generation, partitions or
modem configuration were changed. Battery is 80%, about 33 C.

The synthetic encoding fixture had replaced the visible preview with an
appsink. It therefore did not exercise the corrected GTK NV12 preview branch
together with Venus. It also used a 1920 x 1080 source and explicitly selected
GTK GL rendering, whereas the live trial left the renderer automatic. A new
separately invoked diagnostic retains the production display branch, pumps
GTK events, and combines a 1400 x 1050 preview with 1436 x 1080 recording and
automated zoom. It uses generated pixels, not owner imagery, and preserves
the existing frame-count, timestamp and full-decode assertions. This is a
coverage correction under development, not a claimed crash fix. Full-size
sensor processing and automatic renderer selection still require isolation.


## H.264 control validation

The earlier Baseline/CABAC firmware assertion has a separate, seven-line
candidate guard in `reject-baseline-cabac.patch`. It rejects the final
incompatible combination at `venc_set_properties()` before its first firmware
property operation. Individual control writes remain independent; callers can
set profile and entropy in either order. Non-H.264 codecs remain unaffected.
The standard's Baseline restriction is documented in
[ITU-T H.264](https://www.itu.int/rec/T-REC-H.264-202408-I/en).

`hydraJobs.oneplus8-venus-controls-tests` compiles the actual control setter
cases and the property-entry path, stopping at a sentinel for the first
firmware operation. The original source fails the invalid-combination
assertion. The patched source passes 72 codec/profile/entropy/order cases,
including repair and retry after rejection, with address/undefined-behavior
sanitizers. Linux checkpatch reports no errors, warnings or strict checks.
Evidence: `oneplus8-venus-controls-{red,green,build}*` in artifacts.

The native Kbuild check now passes through
`hydraJobs.chimera-venus-controls-modules` on Pyrocene with persistent
`/var/cache/ccache`. It compiles the three Venus modules with `-Werror`, checks
modpost and dependency exports, and verifies the final configuration against
the existing build baseline. Host inspection confirms AArch64 relocatable
modules and matching vermagic; hashes are recorded in
`oneplus8-venus-controls-native-audit.json`. The inherited configuration phase
prints override warnings and fixup attempts print three `patchelf: wrong ELF
type` notices; the final module-format and config checks pass. This is not a
warning-free packaging build.

The patch is not applied to either running kernel. The standalone build uses
the camera kernel baseline, not the currently booted power-domain candidate;
an integrated kernel build and controlled boot remain required. Live Venus
replacement remains unsuitable. It does not explain the latest reset, whose
app already selected High/CABAC.


## Displayed encoder isolation

Generated-color recording now tests the GPU NV12 preview conversion and Venus
simultaneously. A GtkPicture test with forced GskGLRenderer passes 15 fps
(145 decoded frames), but fails the 30 fps stream-duration assertion: 249
frames end at 8.30 seconds while audio continues to about 9.52 seconds. A
repeat with timing instrumentation reaches the same boundary. Neither test
resets the phone or reports a new codec/IOMMU fault; runtime PM suspends after
cleanup. The original timing hook lacked periodic source checkpoints, so it
does not localize where the source first falls behind.

With automatic renderer selection, GTK chooses GskVulkanRenderer. The same
fixture passes 15 fps (146 frames) and 30 fps (282 frames), including full
decode, timestamp, audio-duration and zoom checks. Preview lateness warnings
remain. This is evidence against forcing OpenGL as a fix, not a diagnosis of
the real-camera reset. Receipts are `oneplus8-camera-venus-displayed-nv12-*`.

Commit b423e41d replaces that separate GtkPicture with the production
Viewfinder widget, including GtkGraphicsOffload and its realization/layout
path. It also adds an explicitly selected 3992 x 3000 generated source, while
retaining 1400 x 1050 preview and 1436 x 1080 recording. Native package checks
pass 35 Aperture and three UI tests, with three hardware tests ignored. The
canonical derivation matches the staged app. These generated-source checks
still omit the physical sensor and libcamera ISP; full-sized CPU color-bar
production is not equivalent to the sensor's processing cost.


### Production widget and diagnostic negotiation

The real Viewfinder fixture reaches 146 decoded frames at 15 fps, but its
first 30 fps run ends video at 8.367 seconds versus 9.613 seconds of audio,
even with Vulkan. No reboot, codec fault or failed service occurs. This
performance result alone does not establish the cause of the physical reset
or prove that graphics offload is responsible.

The checkpoint and graphics-offload-disabled comparisons both stop early
at a diagnostic race: encoded output caps become visible before input caps.
Their 30 fps comparisons are inconclusive. The fixture now waits, with a
bounded deadline, for both pads to negotiate before inspecting formats. Native package checks pass 35 Aperture and three UI tests, with three
explicit device tests ignored; no runtime application behavior changes. GTK's
supported diagnostic switch is GDK_DISABLE=offload, documented at
https://docs.gtk.org/gtk4/running.html .

These runs keep the battery at 80%, with observed voltage 4.094–4.132 V and
battery temperature 31.2–32.0 C. These sampled values do not rule out a short
transient during the earlier real-camera reset. Receipts use
oneplus8-camera-venus-widget-nv12-{auto,checkpoints,no-offload}; an aggregate
is saved as oneplus8-camera-venus-display-isolation-summary.json.


Repeating the earlier GtkPicture control under the same conditions also fails
30 fps (video 8.233 seconds, audio 9.474 seconds), while 15 fps passes with
148 frames. The earlier Vulkan pass is not consistently reproducible. Do not
attribute the slowdown to Viewfinder or graphics offload from these results.
See oneplus8-camera-venus-picture-nv12-control.json. The corrected fixture
waits for both encoder input and output caps; rustfmt accepts the full file.


### Completed generated-source checks

The negotiation correction is committed as d88dfcea and passes the native
build and Rust 2024 formatting check. The committed canonical derivation
matches gjmpyvvidy2mv878i4i8fa59n89jfiwm; the diagnostic is staged without a
system switch.

With the corrected fixture and periodic timing hook, 15 fps passes with 143
frames. The 30 fps stream fully decodes but fails the duration bound: video
ends at 8.867 seconds versus audio at 9.427 seconds. At the 240-frame source
checkpoint, 7.967 seconds of nominal timestamps spans 8.407 seconds of wall
time. Source pushes consume 6.996 seconds cumulatively, including 4.706
seconds pushing downstream from the linear DMA adapter. These are nested
synchronous durations, not independent GPU execution measurements. They show
that CPU pattern generation alone does not explain the shortfall; they do
not yet identify the blocking component. See oneplus8-camera-venus-widget-nv12-negotiated.json and
oneplus8-camera-venus-widget-pacing-summary.json in the artifact directory.

The 3992 x 3000 generated source also completes without a reset. It passes
15 fps with 147 decoded frames, then fails the 30 fps minimum frame-count
check with 234 decoded frames. This is not full 30 fps acceptance. The test
uses the real preview widget and GPU crop/convert/display/encoder paths but
omits the physical sensor, libcamera ISP and normal application lifecycle.
Its outcome cannot establish the cause of the real-camera reset. Evidence:
oneplus8-camera-venus-widget-nv12-native.json and its kernel/power/trace logs.

All nine generated runs retain boot
<runtime-boot-id> without new codec/IOMMU errors or failed
services. Diagnostic services and probes are removed, idle inhibition is
stopped, and Venus returns to runtime suspension. Battery remains 80%, at
32.4 C in the final readback; the cellular interface remains up. No new
reboot, kernel replacement, system switch or Crystal update occurred.
The next reset investigation must include the real sensor/ISP workload and
host-streamed crash evidence; keep hardware encoding opt-in meanwhile.


## Real sensor and ISP isolation

A separately ignored `venus_camera_recording` diagnostic now opens an
explicit PipeWire camera serial through the normal provider. The host runner
requires a unique inactive rear libcamera node advertising BGRx 3992 x 3000,
keeps the source at 30 fps, and selects 15 or 30 fps recording. It shares the
existing GPU crop/conversion and hardware recording code. Visible preview is
separately selectable; generated audio avoids conflating microphone setup.
Clips live only in the bounded user service's runtime directory and are
removed on service exit. Host observers preserve kernel, power and provider
logs; readback requires the camera inactive and the encoder suspended.

Commit 42692a46 adds the diagnostic. Its native package passes 35 Aperture and
three UI tests, with four explicit device tests ignored. Both initial real
rear captures (15 and 30 fps, preview hidden) complete without resetting the
phone or restarting the provider. Verification stops before full decode on
an overly exact rate comparison: MP4 reports 500000000/33333333 and
500000000/16666667 fps, respectively, instead of exact integer ratios.
A one-nanosecond frame-period tolerance builds successfully in aee8c5b1
(36 Aperture and three UI tests), but fresh captures report 46/3 and 117/4
fps. Upstream qtdemux calculates this value from average sample duration;
it is not the configured encoder rate. Commit 7af55684 checks the
negotiated encoder rate directly and reports the MP4 estimate; its native
build passes 35 Aperture and three UI tests, with four device tests ignored. Existing
minimum decoded frame counts, monotonic timestamps, full decode and
500 ms audio/video end bounds remain unchanged. The native build retains
existing decoder negotiation and fontconfig warnings; passing unit tests
do not establish a warning-free pipeline. Preserve the initial failed
receipts as failed verification, not accepted videos.

The 30 fps trace shows about 30 incoming frames per second but fewer outputs
around the GPU shader. The source timestamp guard is attached there. A QoS
trace records no upstream QoS events, despite the shader's QoS property being
enabled; disabling it is not justified by that observation. The source
timing hook finds eight non-increasing timestamps in both 15 and 30 fps
captures. A sample reverses by 232.5 ms at pipewiresrc output;
all eight stale frames are absent after the shader's timestamp guard. Keep
that guard: allowing those frames would reintroduce invalid parser timing.

A further hook observes SPA header sequence numbers and timestamps before
GStreamer conversion. Its first run aborts because RTLD_NEXT cannot resolve
a dependency loaded with the plugin's local symbol scope; the corrected hook
resolves the already loaded library with RTLD_NOLOAD. That run has no stale
timestamps, but skips frame sequences 1 to 18 during startup and another
eight frames later, with a 298.9 ms gap. Raw and GStreamer timestamps differ
by one constant offset throughout. The two observations distinguish
intermittent stale frames and missing source frames from encode failures;
they do not establish a clock-conversion bug or explain the physical reset.

Evidence prefixes in artifacts: oneplus8-camera-venus-sensor-selection,
*-sensor-build, *-sensor-nv12-15-offscreen, *-sensor-nv12-30-offscreen and
*-sensor-nv12-30-qos, *-sensor-nv12-15-rounded, *-sensor-nv12-30-pts and
*-sensor-nv12-30-raw-local. These captures retain boot
<runtime-boot-id> with no failed services, inactive camera
and suspended encoder afterward. Normal Camera defaults and Crystal remain
unchanged.

Source for the MP4 frame-rate estimate:
[GStreamer 1.28.4 qtdemux](https://github.com/GStreamer/gstreamer/blob/1.28.4/subprojects/gst-plugins-good/gst/isomp4/qtdemux.c),
`gst_qtdemux_guess_framerate()`.

With that correction, the hidden-preview rear diagnostic fully decodes at
both rates: 145 frames at 15 fps and 268 at 30 fps, each about 9.70 seconds,
with increasing decoded timestamps, matching packet counts and audio/video
ends within the 500 ms limit. This is decoding acceptance, not smoothness
acceptance: the largest frame gaps are 564.7 ms and 299 ms, respectively.
The raw SPA headers themselves show sequence reuse/out-of-order delivery:
70, 71, 80, 73 ... 80 at 15 fps; 24 stale frames occur in the 30 fps run.
The fault precedes GStreamer clock conversion. Copies retained by a slow
consumer are a hypothesis, not yet a proven root cause.

Also investigate encoder bitrate: these temporary clips are 57.7 MB and
105.1 MB at 15 and 30 fps despite a requested 6 Mbit/s bitrate. Captures are
deleted after verification. Do not infer useful compression from decoding
success alone.

Upstream PipeWire recently addressed last-buffer starvation in
[bf3951e](https://github.com/PipeWire/pipewire/commit/bf3951e) and consumer
buffer-count selection in
[cebbb24](https://github.com/PipeWire/pipewire/commit/cebbb24). The inspected
local source lacks those changes. The upstream notes explicitly leave
producer overwrite safety unresolved; neither patch is a demonstrated fix
for this device's reset or stale-frame sequence. A process-local
`use-bufferpool=false` comparison is prepared before changing the provider.

The copy-source comparison finishes without a reset or codec error, and has
no stale raw/source timestamps, but yields only 84 decoded frames in about
10 seconds. This does not pass the 30 fps minimum and is not suitable for
retention. Copying full 3992 x 3000 BGRx frames adds substantial work and
changes producer/consumer timing; the comparison does not by itself prove
that shared buffers caused the reset. `use-bufferpool=false` remains confined
to the diagnostic. See `*-sensor-nv12-{15,30}-decoded` and
`*-sensor-nv12-30-copied`, with compact `-summary.json` receipts.

Next: qualify the simultaneous real camera, displayed preview and encoder,
then investigate frame-pool lifetime and bitrate with measured boundaries.
The phone remains on the same boot; camera cleanup and encoder suspension
pass. Hardware encoding is still opt-in, and Crystal is unchanged.

## Displayed real rear-camera qualification

After the owner unlocks Chimera, both real-camera tests pass with the actual
Viewfinder, GskVulkanRenderer, GPU NV12 preview conversion and High/CABAC
Venus encoding active together. At 15 fps, all 141 encoded frames decode over
9.497 seconds; at 30 fps, all 274 frames decode over 9.632 seconds. Both
retain color metadata and increasing decoded timestamps, with audio/video
ends inside the existing 500 ms limit. Six automatic zoom changes occur in
each recording. No reset, new codec/IOMMU error or failed service occurs.

Smoothness and bitrate remain open: the largest decoded gaps are 298.7 and
299 ms, and files are 56.0 MB and 108.7 MB despite requesting 6 Mbit/s.
The raw source still returns stale/out-of-order frame sequences. This does
not reproduce or explain the owner's full-app reset. These bounded tests
use generated audio and six fixed zoom steps; they do not cover the normal
app's microphone, interaction event stream, gallery or complete lifecycle.
Do not equate this narrower success with general hardware-encoding release.

Receipts: `oneplus8-camera-venus-sensor-nv12-{15,30}-displayed.json`, matching
kernel/power/provider/trace logs and compact `-summary.json` files. Temporary
media is deleted; camera and encoder are inactive/suspended afterward. Idle
inhibition is explicitly stopped. The boot and installed system are
unchanged; Crystal and normal software-encoding defaults are unchanged.

## Encoder bitrate and frame identifiers

The 6 Mbit/s rear-camera trials produce about 90 Mbit/s of encoded payload.
A traced constant-bitrate comparison still produces about 65 Mbit/s. NAL
inspection finds picture slices rather than filler data, with slice QPs
mostly 12 to 15. MP4 overhead is small. Both modes decode completely and
release the camera and encoder; neither is suitable for release as tested.

The live HFI trace confirms the configured rate is 30 fps (1966080 in Q16),
but submitted frame timestamps are 0, 1000000, 2000000 microseconds, and so
on. GStreamer uses tv_sec as a frame identifier, matching the V4L2 encoder
association contract. Firmware instead uses these timestamps for its rate
controller unless HFI_PROPERTY_PARAM_VENC_DISABLE_RC_TIMESTAMP is enabled.
The existing driver packetizer implements this property but encoder setup
does not send it. This is a concrete timing mismatch, with its compression
impact still awaiting the corrected-kernel comparison.

The isolated `chimera-venus-rate-{kernel,system,boot}` candidate enables the
property, preserves timestamps for frame association, and retains the
previously tested Baseline/CABAC guard. Its 60 actual-source host cases cover
three codecs, five frame rates and every early property failure; the test
fails on unmodified source and passes with the patch. The existing 72
profile/entropy cases also pass. Strict checkpatch reports no errors,
warnings or checks. Native build uses persistent ccache. No live Venus
module replacement is attempted.

The first-word property trace also reports a 2 Mbit/s peak request, but HFI
4xx/6xx packetization does not implement that property and returns
ENOTSUPP, which the caller treats as success without sending it. Do not
mistake that trace for a firmware-applied bitrate ceiling.

Evidence: `oneplus8-camera-venus-bitrate-summary.json`, the corresponding
`sensor-nv12-30-{vbr-bytes,cbr-bytes,vbr-headers,cbr-headers,firmware-time}`
receipts, and `oneplus8-venus-rate-{red,green,host-build}*`. The original
physical recording reset and stale PipeWire source frames remain separate,
unresolved findings. This candidate has not yet passed on-device testing.

References:

- [GStreamer buffer identifiers](https://github.com/GStreamer/gstreamer/blob/1.28.6/subprojects/gst-plugins-good/sys/v4l2/gstv4l2bufferpool.c),
  `gst_v4l2_buffer_pool_qbuf()`.
- [V4L2 encoder buffer association](https://docs.kernel.org/userspace-api/media/v4l/dev-encoder.html#encoding).
- [Qualcomm downstream timestamp control](https://android.googlesource.com/kernel/msm.git/+/494fd11726717faabf58dbf2d7f56e58baafdda1/drivers/media/platform/msm/vidc/msm_venc.c).

## Configured-rate fix verified on Chimera

Chimera now boots the rate-control candidate on boot
`<runtime-boot-id>`. The image audit and direct boot-partition
readback passed. Only `venus-enc.ko` changed among 726 in-tree modules; the
kernel configuration, device tree and encrypted-root policy are preserved.
The native kernel build used persistent ccache on Ideal.

The corrected real rear-camera GPU NV12 tests request 6 Mbit/s and produce:

| Rate | Decoded frames | Duration | File size | Container bitrate |
| --- | ---: | ---: | ---: | ---: |
| 30 fps | 263 | 9.798 seconds | 6,633,611 bytes | 5.42 Mbit/s |
| 15 fps | 145 | 9.698 seconds | 7,327,019 bytes | 6.04 Mbit/s |

Every encoded frame decodes, header parsing reports no errors, and slice QPs
rise from roughly 12–15 to 23–33 at 30 fps. The HFI trace confirms the new
timestamp-control property is enabled. Both runs complete on the same boot
without codec errors and leave the camera inactive and encoder suspended.
This confirms the timestamp interpretation caused the excessive bitrate.

Frame delivery remains a separate issue: the largest decoded gaps are
565 ms at 30 fps and 332 ms at 15 fps. The 30 fps raw source has no backwards
timestamps in this run, but still skips sequences, including two roughly
299 ms gaps after startup. These tests use generated audio and a hidden
preview; they do not establish normal-app stability or explain the earlier
whole-device reset. Hardware encoding remains opt-in pending full-app checks,
and Crystal is unchanged.

Evidence: `oneplus8-camera-venus-sensor-nv12-{15,30}-rate-fixed.json`, their
`-summary.json` receipts, and `oneplus8-camera-venus-rate-{audit,runtime}.json`
in the flat artifact directory. Temporary recordings are deleted after
validation. Normal cellular IPv4 and IPv6 checks and failed-service checks
also pass after this boot.

## Full-app capture restart failure

The corrected normal Camera trial records a 13.451-second rear clip with
microphone audio. All 403 video frames decode with FFmpeg's strict error
handling; the maximum packet timestamp gap is 66.333 ms. The roughly
12.07 Mbit/s container rate matches the app's higher quality selection.

A second capture starts three seconds later but leaves an empty file.
The owner confirms that Camera froze after tapping Record again. The app's
main thread is blocked in `Viewfinder::stop_recording()` ->
`gst_camera_bin_stop_capture()` -> `gst_base_src_send_event()`, waiting for
the microphone stream lock while sending EOS. The audio source is blocked
on a full downstream queue. The PipeWire source and encoder input queue
are paused with `GST_FLOW_FLUSHING`; there is no pending bus error.
These are observed consequences, not yet the cause of the flushing state.

No new kernel codec/IOMMU fault or whole-device reset occurs. Camera is
terminated after collecting thread stacks, scalar pad states and a pipeline
DOT graph. The camera and encoder release without reboot. An extended
ignored device test now covers successive recordings on the same pipeline,
instead of constructing a fresh pipeline for each clip. Its result is below.

The startup gallery error is separate: an empty clip from the earlier
14:09:41 local-time reset is still present. Both empty files are preserved;
no user photos or recordings are deleted or copied off the phone.
Evidence uses `oneplus8-camera-venus-rate-app-*` and
`oneplus8-camera-gpu-app-venus-rate-app-validated-recordings.json`.

The Venus candidate configuration now has shared helpers for Chimera and
Crystal. Evaluation proves Chimera's three output paths are unchanged.
Crystal's candidate built natively with persistent ccache, but is not
deployed while this application failure remains unresolved.

## Reproduced restart failure and candidate correction

The real rear-camera fixture now reproduces the restart failure without user
interaction. The first clip decodes all 256 frames. On the second capture,
GStreamer dequeues an empty capture buffer before any frame is encoded and
interprets it as end of sequence. That pauses its output task and flushes the
input pool; the preview then times out. During failed-session cleanup, the
kernel reports an SMMU fault and a firmware exception. Driver recovery completes
and runtime PM suspends the codec on the same boot. This later fault must not
be confused with the first cause of stopped frame delivery.

The encoder stays in `VENUS_ENC_STATE_STOPPED` after drain and STREAMOFF.
Before the next `start_streaming()` callback, vb2 invokes `buf_queue()` for
queued buffers. `venc_vb2_buf_queue()` sees the stale state and completes those
buffers with zero payload instead of forwarding them to the new session.
`reset-encoder-state.patch` adds an encoder stop callback which resets that
state after the existing firmware teardown. Draining without STREAMOFF retains
its previous behavior. The [stateful encoder interface][encoder-api] requires
streaming restart to resume encoding.

The host regression compiles the actual stop and buffer-queue callbacks with
firmware stubs. It fails on the original driver because queued buffers are
lost after a drained stream, then passes 48 combinations of encoder state,
queue stop order and teardown failure with the patch. ASan/UBSan are enabled.
This establishes the host state defect, not hardware success. Checkpatch
reports zero errors, warnings or checks. A native ccache build of
`chimera-venus-restart-{kernel,system,boot}` is in progress; device validation
will reuse the unchanged two-recording fixture.

Evidence: `oneplus8-camera-venus-sensor-nv12-30-repeat-red*`,
`oneplus8-camera-venus-restart-host-{red,green}.log`, and
`oneplus8-camera-venus-restart-test-build.json` in the flat artifact directory.
Camera is closed, no phone reboot was needed for this diagnostic, and the
hardware-encoding default remains disabled.

[encoder-api]: https://cdn.kernel.org/doc/html/latest/userspace-api/media/v4l/dev-encoder.html

## Restart correction on Chimera

The assembled restart image passed its audit and direct boot-partition
readback, then booted normally. Its only changed kernel module is
`venus-enc.ko`; the kernel configuration, DT and encrypted-boot policy match
the retained image. The new image remains installed.

The same two-recording device regression now passes at both 30 and 15 fps.
The 30 fps clips decode 258 and 252 frames; the 15 fps clips decode 142 and
141 frames. All four clips finalize and decode completely, with no kernel
codec/IOMMU error or reset. Camera becomes inactive and the codec returns to
runtime suspend after each test. The remaining maximum frame gaps are about
299 ms at 30 fps and 333 ms at 15 fps; this restart correction does not claim
to solve every source-pacing pause.

Normal Camera has reopened with opt-in hardware encoding and the repeat
fixture's exact package. The owner confirms that consecutive rear recordings
start normally and play with video and microphone audio. All five saved clips
from that run decode completely: 1,071 video frames, increasing timestamps
and no new codec fault or reset. Four rear clips have maximum frame gaps of
66 ms; the other clip has one 299 ms gap. Startup still reports the known empty
old gallery clip; no user media is removed. Crystal's restart candidate uses
the same shared configuration helper, and evaluation confirms that extracting
that helper leaves Chimera's three built output paths unchanged.

The subsequent front-camera check passes video, sound and photo capture. Its
saved clip decodes all 212 frames. The owner reports good playback but a
sluggish recording preview; the preview sink logs late-buffer drops. The
file also has a maximum timestamp gap of 465 ms, so successful playback does
not establish perfectly even frame delivery. Preview scheduling and source
pacing remain separate performance work; the restart regression is resolved.

Evidence: `oneplus8-camera-venus-sensor-nv12-{15,30}-repeat-green.json` and
`-summary.json`, `oneplus8-camera-venus-restart-{audit,runtime}.json`, and
`oneplus8-camera-venus-restart-app-*` in the flat artifact directory.

## Persistent hardware encoding and preview scheduling

Both phones now retain the shared hardware Camera profiles. Crystal also
passes repeated rear recording, front recording, playback with microphone
audio and photo capture. All four saved clips decode completely, totaling
2,003 video frames. The normal desktop launcher supplies the NV12 and Venus
flags, and Hardware Video Encoding defaults on while remaining editable.
Software playback remains selected; hardware decoding is separate work.

Chimera's front recording preview improved when its live sink stopped
scheduling frames against the pipeline clock. Its normal 5 ms lateness budget
was dropping useful preview frames. The shared `live-preview-scheduling.patch`
sets only that sink's `sync` property to false. Existing bounded preview queues
and QoS isolation remain in place; recording timestamps and encoding do not
change. The owner accepts smoother preview with normal video and sound, and
all five comparison clips decode (1,128 video frames). Brief recorded frame
gaps remain a source-pacing follow-up; this is not a claim of perfectly even
delivery or an explanation of the earlier isolated phone reset.

Camera follow-ups also include rear LED torch control and flash Off/On/Auto,
coordinated with exposure and capture timing. Those controls need supported
current/thermal limits and cleanup on cancellation, exit or background camera
suspension. They are planned, not enabled by the encoding profiles.

Evidence: `oneplus8-camera-hardware-crystal-validation-summary.json`,
`oneplus8-camera-gpu-app-venus-preview-latest-validated-recordings.json`,
`oneplus8-camera-preview-latest-journal.log` and
`oneplus8-camera-live-preview-*` in the flat artifact directory.

The source fix is retained on both devices. The native build passes 38 tests,
with four explicit hardware fixtures skipped during the build. Chimera's
on-device GPU NV12 capture regression also passes stills, zoom, video and
software playback. Both normal desktop launchers use the new binary and
persistent encoding flags without a diagnostic hook. Neither activation
rebooted the phone or restarted Phosh; kernel, initrd, providers and fingerprint
configuration remain unchanged. Residual source pacing and the other camera
features above remain follow-ups to this completed encoding milestone.

The exact retained binary then passed two consecutive 30 fps real rear-camera
hardware encodes per phone: 264 + 272 decoded frames on Chimera and 284 + 281
on Crystal. Both cameras released and encoders returned to runtime suspend,
with no reset or new codec/IOMMU fault. Live settings confirm GPU soft ISP
mode and enabled hardware encoding. See
`oneplus8-camera-acceleration-completion-audit.json` and
`oneplus8-camera-venus-live-preview-final-{chimera,crystal}-summary.json`.

# OnePlus 8 camera acceleration

Updated: 2026-09-29. Scope: Chimera and Crystal, OnePlus 8 / SM8250.

The owner wants camera work offloaded wherever it provides a measured benefit.
Compare frame delivery, long frame gaps, CPU time, memory traffic, temperature
and energy; an accelerated element name is not proof of a faster pipeline.
Keep CPU fallbacks for unsupported devices and preserve image quality.

## Current processing and priorities

- GPU demosaicing and image processing are deployed on both phones. Overlapping
  GPU work with CPU statistics raised measured rear source delivery from about
  19.3 to 30.1 fps; both phones passed physical acceptance.
- GPU crop, resize and recording color conversion are now deployed on both
  phones with cached CPU mappings for the encoder handoff. H.264 encoding
  remains software. Both phones passed the smoother motion, long-pinch,
  photo/video/audio and color checks.
- Both phones also passed selfie preview/saved mirroring and playback
  brightness checks. Video size/rate controls are shared and accepted.
- Continue measuring end-to-end delivery and transfer costs. Preserve native
  detail for stills, fixed video output caps, focus mapping, rotation, saved
  framing and background source release.
- Keep autofocus control flow asynchronous. Consider GPU statistics/reductions,
  stabilization and tracking only after validating their cost and confidence.
- Video compression belongs on the dedicated Venus/Iris video engine. A prior
  Venus test produced a firmware exception and reboot; the UI must not imply
  this path is qualified. It is separate from GPU image processing.
- The [Venus power candidate](../oneplus8-venus/README.md) is retained on
  Chimera. Its upstream MMCX and clock-table fixes allow repeated 720p30 and
  landscape 1080p30 encoding with automatic runtime suspension, including
  reuse after four minutes idle. Eleven passing sessions decode 990 generated
  frames. The 15 fps failure is now traced to invalid Baseline CAVLC output;
  explicit High/CABAC passes five more sessions and 1,050 generated frames.
  Raw portrait dimensions still trigger a recoverable firmware assertion.
  Real app integration and prolonged operation remain open. Hardware encoding stays
  disabled in Camera; Crystal retains its accepted kernel.

## Crop and scale experiment

The bounded native probe uses rear 3992 × 3000 BGRx input, two 1× to 8× to 1×
ramps, 1436 × 1080 I420 output and OpenH264 software encoding. Both variants
complete 180 frames and keep encoded output caps constant. All pixels and
encoded frames are discarded; the test saves timing/status only.

| Path | Steady mean frame gap | Pinch mean gap | Largest pinch gap |
| --- | ---: | ---: | ---: |
| CPU crop, scale and conversion | 45.66 ms | 38.17 ms | 64.19 ms |
| GPU crop/scale shader and I420 conversion, with upload/download | 71.62 ms | 77.63 ms | 112.97 ms |

These sequential headless tests do not reproduce the reported application
freeze and do not include GTK presentation or Camera's complete recorder.
The headless recorder comparison also completes; its UI reset calls do not
reproduce the stall. That harness has a recording startup gap and can report
a shutdown negotiation warning, so it is not a clean full-app reproduction.

The shader prototype is not integrated: total delivery and process CPU time
are worse. Its GL renderer and actual import path were not recorded, so this
does not establish an efficient hardware baseline or rule out a GPU path
with fewer transfers. The earlier scaling-only experiment also reduced element latency while reducing overall
throughput; see `autofocus.md`.

A subsequent two-frame synthetic and six-frame rear-camera import smoke
uses the deployed GStreamer 1.28.4 tools with headless EGL/GLES. Both select
Mesa 26.1.4 / freedreno / FD650. The camera path reaches DirectDmabuf upload
(the initial negotiation also tries Udmabuf), including conversion to
GLMemory RGBA. All output is discarded. This establishes a working GPU
import path for further work, not zero copies end to end or the cost of
crop, resize, encoder download and presentation. Evidence is
`oneplus8-camera-gl-{renderer,import}.log`.

Evidence: flat artifacts `oneplus8-camera-zoom-pacing-*`, including the C
probe, native Nix build, logs and timing summary. No system, kernel, camera
provider or app package was changed by these measurements.

## DSP and neural accelerator follow-up

The Snapdragon 865 contains Hexagon 698 and a tensor accelerator. Qualcomm's
current QAIRT supported-device table identifies SM8250 as Hexagon V66 with an
`aarch64-android` toolchain. Support for newer Hexagon HTP targets does not prove
that this phone supports the same runtime or that an Android binary runs in
NixOS.

A read-only check on Chimera finds the CDSP, ADSP and SLPI running, plus
`/dev/fastrpc-cdsp` and `/dev/fastrpc-cdsp-secure`. These root-only device nodes
establish an RPC interface, not successful application execution, tensor
access or inference. No permissions, firmware or DSP services were changed.

Useful candidate workloads include subject tracking, image denoising, offline
OCR, small speech models and audio noise suppression. These are proposed use
cases, not enabled features. A DSP/HVX workload and a tensor-accelerated model
are distinct validation milestones.

- [ ] Inventory the device's matching V66 DSP shell and runtime libraries,
  their ABI, redistribution terms and firmware compatibility.
- [ ] Package a bounded FastRPC arithmetic smoke test with verified output,
  timeout and cleanup on the compute DSP. Preserve the working sensor and
  audio services; do not substitute another board's firmware.
- [ ] Validate one small inference model, prove the selected accelerator,
  compare results with CPU execution and measure transfers, latency and energy.
- [ ] Integrate a useful workload only if it beats the CPU/GPU alternative and
  retains a reliable fallback. Do not add a resident inference daemon by default.

Primary references:

- [Qualcomm Snapdragon 865 specifications](https://www.qualcomm.com/smartphones/products/8-series/snapdragon-865-5g-mobile-platform)
- [QAIRT supported devices](https://docs.qualcomm.com/nav/home/QNN_general_overview.html?product=924033590759186372)
- [Qualcomm FastRPC architecture](https://github.com/qualcomm/fastrpc)
- [FastRPC test application](https://github.com/qualcomm/fastrpc/tree/development/test)
- [Qualcomm description of DSP and AIP/HTA runtimes](https://www.qualcomm.com/news/onq/2019/06/running-inference-using-pre-trained-neural-network)

## Video engine investigation retained separately

The current Venus driver defaults to H.264 level 1.0. The earlier 720p30 test
selected that invalid level. Explicit level 3.1 at 1280 × 720 and level 4 at
1436 × 1080 pass host encodebin/OpenH264 tests with 30 frames fully decoded.
This validates profile construction, not hardware encoding or a reboot fix.
Evidence: `oneplus8-camera-encoder-level-host-*` and `*-host.json`.

A Qualcomm-authored August 7 patch proposes reserving the lowest 600 MiB of
Venus IOVA on SM8250. Chimera currently reports only the MSI reserved region.
The patch concerns virtual DMA addresses, not a physical 600 MiB allocation.
It is an investigation lead, not a proven cause or verified upstream merge.
No kernel changes or hardware encoder trials were made during the zoom audit.

Reference: [SM8250 Venus IOVA reservation proposal](https://lists.openwall.net/linux-kernel/2026/08/07/632).
The isolated `oneplus8-video-iova` worktree remains unchanged. Its scratch
DTS reconstruction still needs the legacy-header 0021 CDSP interconnect and
0024 DMIC clock patches applied before comparing its baseline to the running
DTB. Do not treat the current mismatched reconstruction as validated.

## Actual application trace and timestamp correction

Both owner reproductions reached an MP4 muxing error followed by Camera's
camerabin assertion and process abort. The phone did not reboot. The second
status-only trace locates non-increasing presentation timestamps at
`pipewiresrc0:src`, before native cropping. A repeated timestamp then reaches
OpenH264 and `h264parse1` emits an encoded frame with no PTS. The MP4 muxer
rejects that frame. The trace checks `PTS <= previous PTS`, so the source
observation alone does not distinguish duplicate from backward timestamps.

Recording output stays fixed at I420 1436 × 1080, 30 fps, square pixels;
58 native-crop CAPS updates do not change the recording output dimensions.
This distinguishes the failure from the earlier crop/pixel-aspect defect.
Muxer output buffers can normally have missing or interleaved timestamps;
the relevant failure is the missing timestamp on its encoded video input.

The application patch `monotonic-live-timestamps.patch` rejects stale raw
frames at the native crop sink before cropping or encoding, retaining the
newest accepted PTS. It preserves valid timestamps, does not invent missing
ones, resets for new streams/segments, flush completion and pipeline restart,
and does not reset for zoom-related CAPS changes. This is a recording
robustness correction; the original source of non-increasing delivery in the
PipeWire/libcamera path remains to be explained.

The regression first failed with `[0, 100, 200, 100, 200, 300]` milliseconds
passing through. The corrected test preserves `[0, 100, 200, 300]`, including
across CAPS changes and restarts. Another test completes actual OpenH264,
H.264 parsing and MP4 muxing with this faulty input. All 32 Aperture and
three UI tests pass on both the host and the native ARM build. Existing
headless X/Mesa and synthetic decoder-negotiation warnings remain recorded;
the new timestamp and MP4 regressions pass. Both system closures are built
and match clean canonical master. Chimera has retained the correction as
system `rg297qijx08x68h9l9fq2vmnjvpxc7wg`, app
`a7j1mnnmpyikky0d8zdblz13irmkb0hm`. Crystal's candidate
`r9diy9ilihn42k91v79yx2213dqg88pi` is built and rooted locally but is not
selected; it retains the accepted GPU-overlap release.

The switch preserves boot, firmware, fingerprints, root policy, calibration,
audio and other apps. Chimera's boot ID, Phosh PID 1138 and WirePlumber
PID 73769 are unchanged, and neither system nor user services have failed.
The owner completed the guard's physical check: two recordings finalized
without the previous MP4 timestamp failure, but preview pauses and visible
blocks, tearing or distorted shapes remain. This is a partial correction,
not complete recording acceptance. The two files contain 363 and 347 video
frames, no missing or non-increasing packet PTS, and continuous AAC audio.
Software decoding completes without errors. Frame gaps reach 299 ms; valid
H.264 syntax does not establish that encoded pixels or playback look correct.

The hook never maps pixels. The actual app retains GStreamer 1.28.4; the
standalone benchmark linked 1.28.6 with 1.28.4 plugins, so its success was not
full-app acceptance. The first process abort generated a system coredump;
it was not copied out and has now been removed. Core dumps were disabled
for the second diagnostic and the correction check.
No extra camera photos or videos were captured by the tracer.

Evidence: `oneplus8-camera-pinch-trace-chimera.log`,
`oneplus8-camera-pinch-timestamps-chimera.log`,
`oneplus8-camera-stale-frames-red.log`,
`oneplus8-camera-stale-frames-green.log` and
`oneplus8-camera-stale-frames-build.*` in the flat artifacts directory.

## Preview feedback discards recording frames — 2026-09-28

The next owner reproduction used metadata-only tracing at the raw source,
native crop, preview scaler, video rate filter, encoder and preview queue.
It captures source DMA-BUFs, changing crop allocation between DMA-BUF and
SystemMemory, and SystemMemory scaler/encoder input. No frame carries the
GStreamer CORRUPTED flag. TAG_MEMORY and DISCONT flags are not pixel-error
reports. Source buffers occupy 48,384,000 bytes for 3992 × 3000 BGRx
input, larger than tightly packed pixels; shared-buffer acceleration must
preserve its video metadata and padding.

Preview QoS is enabled on the live crop and scaler. The sink's feedback
travels upstream into shared capture processing. All 49 source frames
missing at crop output inside the comparable trace interval fall below the
latest preview QoS threshold. Two 199 ms video timeline gaps occur there;
a separate 299 ms gap already exists at source output. This identifies a
cause of dropped recording frames, but not every source gap or the reported
pixel corruption. The trace itself adds diagnostic overhead; gap timing is
not a clean performance benchmark. The corresponding 16.408-second MP4
has 435 video frames, increasing timestamps, a 299 ms maximum video gap
and continuous AAC timing. All 435 frames decode without errors; this
checks codec validity, not the absence of visible artifacts.

`isolate-preview-timing.patch` stops preview QoS at the viewfinder's input
boundary. The display and QR queues retain at most two queued frames,
dropping older preview frames rather than blocking the shared source.
Recording queues and timing remain unchanged. This avoids accumulating
preview latency without making its display deadline a recording deadline.

Two real-pipeline regressions fail before the change: injected 200 ms
preview lateness loses recording frames at 100 and 200 ms, and a blocked
preview stalls recording after its first 12 frames. Both pass after the
change; recording retains every frame while the blocked preview resumes
with its two newest queued frames. All 34 Aperture and three UI tests pass
on both the host and ARM. Existing headless display and synthetic decoder
warnings are retained. Nix commit `a6b85fef` is merged and pushed to master;
canonical master and the development checkout resolve identical outputs.

Chimera retains system `9c38vm9sngi6nidwq131ssk7jhyazqr4`, app
`q6bdzi43s88awpljr98n45wkk71zrqpc`. Boot, Phosh and WirePlumber did not
restart, and no system or user services failed. Kernel, camera provider,
calibration, fingerprint and root policy audits pass. Crystal's candidate
`nq7gq0p3618z7j8nkccgazw8xy15dhcd` is built and rooted locally but not
deployed. The owner now reports brief pauses without visible corruption in
the actual recording/playback check described below. Crystal promotion
remains held while recording smoothness is investigated.

Evidence: `oneplus8-camera-frame-delivery-{chimera.log,summary.json,qos.json}`,
`oneplus8-camera-stale-frames-recordings.json`, and
`oneplus8-camera-preview-isolation-{red,focused,green}.log` in the flat
artifacts directory. The completed verbose trace app was closed cleanly;
its successor restricts QoS logging to the relevant boundary while recording.

References: [GStreamer QoS design](https://gstreamer.freedesktop.org/documentation/additional/design/qos.html)
and [queue limits and leaking](https://gstreamer.freedesktop.org/documentation/coreelements/queue.html).

## Recording comparison and source controls — 2026-09-28

The first favorable smoothness reply covered preview only. The diagnostic
app was reopened as `oneplus8-camera-preview-isolation-repeat-preview.service`,
PID 85333, at 18:09:59 UTC. The owner then recorded and played video, reporting
**brief pauses only, with no corruption**. This is a qualified improvement,
not proof that all recording defects are resolved. The app subsequently
closed cleanly at 18:13:16 UTC.

Three completed clips contain 592, 696 and 153 H.264 video packets, matching
the encoder trace counts exactly. Video timestamps increase throughout each
clip; their maximum gap is about 299 ms. AAC timestamps remain continuous,
with a maximum interval of 23.22 ms. Analyze each recording separately:
idle time and camera changes between recordings are not lost video frames.

No preview QoS event reaches the shared crop during these recordings. The
remaining 299 ms gaps are already present at the PipeWire source and survive
crop, scaling and encoding. Source output also replays old frames in groups
of eight: one observed group repeats sequence numbers 214–221 twice within
about 0.4 ms before fresh sequence 222 arrives. The timestamp guard rejects
these old frames. The underlying producer/recycling cause is still unproven;
do not attribute it to sensor damage or an encoder failure from this evidence.

Three bounded controls use the retained source stack, without the app UI:

| Control | Traced source frames | Maximum timestamp gap | Backward steps |
| --- | ---: | ---: | ---: |
| Small output with no added consumer delay | 179 | 33.55 ms | 0 |
| Same output with 80 ms consumer delay | 179 | 299.12 ms | 0 |
| CPU crop/scale/encode with automated zoom ramps | 179 | 299.10 ms | 0 |

Each pipeline processes 180 frames; the first source frame precedes the
recording-triggered trace. Slower downstream processing reproduces the large
timestamp gaps but not the old-frame replay. This separates a throughput and
buffering problem from the additional replay observed in the application.
No image or encoded video files are retained by these controls.

A second GPU comparison uses the exact deployed GStreamer 1.28.4 and native
FD650 renderer. All three modes complete 180 synthetic frames and 180 rear
camera frames, with fixed 1436 × 1080 encoded output and no long wall-clock
stall. During the automated zoom ramp, mean output intervals are:

| Processing path | Rear mean interval |
| --- | ---: |
| CPU crop/scale and color conversion | 39.44 ms |
| GPU crop/scale and I420 readback | 81.08 ms |
| GPU crop/scale, packed RGBA readback and CPU I420 conversion | 61.20 ms |

Packed readback improves on the earlier three-plane GPU path but remains
slower than the current CPU route in this bounded comparison. These are
single-run diagnostic measurements, not an energy benchmark or evidence
against GPU acceleration generally. Neither alternative is deployed. A
useful next acceleration experiment must avoid those readback costs and
preserve buffer lifetime, layout and synchronization through the consumer.

Evidence: `oneplus8-camera-preview-isolation-repeat-{chimera.log,recordings.json,summary.json}`,
`oneplus8-camera-source-controls.json`, and
`oneplus8-camera-zoom-pacing-packed-rgba-native.json` in the flat artifacts
directory. The summary now separates all three recordings. Kernel and
WirePlumber logs for the reproduction are retained alongside it. No system
switch, reboot or desktop/provider restart was needed for these controls.

## Shared linear GPU render targets — 2026-09-28

The next prototype renders the crop/scale shader directly into linear GBM
DMA buffers, using GStreamer's foreign DMA buffer pool. This avoids the
previous texture readback path. A strict adapter verifies single-plane
AB24/RGBA, a linear modifier and actual video strides before CPU color
conversion and software encoding. The 1436 × 1080 render target has a
5888-byte stride. No pixels or encoded output are saved by these probes.

A synthetic lifetime check retains four distinct output buffers while the
pipeline processes 180 frames. Before correction, the visible pixels of all
four buffers change after delivery; none of the 180 shader outputs carries
GL completion metadata. Waiting for GPU completion with a diagnostic
`glFinish()` makes all four remain unchanged. Thus the initial approximately
35.75 ms rear output interval is not a qualified performance result: its
consumer can observe incomplete rendering. This does not prove the cause of
the separate old-frame replay in the deployed app.

Source inspection identifies a lost allocation request in `GstGLFilter`:
the parent allocation handler removes GL sync metadata before the filter
checks whether its output pool needs it. The patch in
`pkgs/gstreamer-patches/oneplus8-camera-gl-sync.patch` preserves that request.
The regression removes inherited upload metadata after waiting for upload
completion, then requires the shader to supply its own output metadata.
Without that isolation, copied upload metadata masks the missing allocation.
The isolated regression fails on the original library at `sync != NULL`.

A standalone Nix regression package is available at
`pkgs/gstreamer-patches/glfilter-sync-check.nix`. It builds the patched library
and runs with its own plugin path, without changing the system packages.
Call it using the same pinned `gst_all_1` as the mobile image; the current
mobile pin is GStreamer 1.28.4. On Chimera, the headless test uses
`GST_GL_PLATFORM=egl GST_GL_WINDOW=surfaceless GST_GL_API=gles2`.

The repository's wrapped regression passes on Chimera with the corrected
library. The subsequent synthetic run reports completion metadata on all
180 frames, zero missing metadata, no forced `glFinish()`, and all four
retained buffers unchanged. Both native camera comparisons complete all
180 frames, use one fixed output CAPS event, and discard their output.
The shared GPU route uses the FD650 renderer and the verified linear stride.

| Correctly synchronized path | Steady mean interval | Pinch mean interval | Largest pinch interval |
| --- | ---: | ---: | ---: |
| CPU crop/scale and conversion | 45.52 ms | 39.64 ms | 58.41 ms |
| GPU crop/scale into linear DMA buffers, CPU I420 conversion | 68.60 ms | 66.67 ms | 92.71 ms |

Correctness is improved, but this route is still slower than the CPU route.
The earlier unsynchronized result must not be presented as a speedup. These
are bounded single-run diagnostics, not an energy benchmark or full Camera
acceptance. Before integration, profile the full-size GL conversion, render
completion and CPU mapping costs; then validate pixel colors/geometry and
consumer overlap as well as timing. The app-specific source replay remains
a separate unresolved observation.

The patch is retained for upstream work, but no system GStreamer package or
Camera app is changed by the standalone test. Crystal promotion remains
held. Evidence: `oneplus8-camera-gl-sync-{red,green}.log`, the standalone
package build manifest, and `oneplus8-camera-shared-gpu-synced-native.json`
with its per-case logs. Prototype C/Nix sources and the runner remain in the
flat artifacts directory; current test closures have flat GC-root links.

Post-test checks retain the same boot, compositor, Phosh and WirePlumber
processes, with no failed services and no active video source. Chimera is at
79%, not charging. Kernel logs record existing Venus encoder/decoder
runtime-PM usage-count underflows at probe startup. The pipeline explicitly
uses OpenH264 software encoding; these separate warnings remain recorded in
`oneplus8-camera-shared-gpu-synced-kernel.log`.

## Consumer overlap, pool reuse and framing — 2026-09-28

Stage probes separate synchronous element time, rendering completion and CPU
thread time. The full-size `glcolorconvert` is already passing RGBA through;
it is not the expensive conversion originally suspected. CPU conversion to
I420 and software encoding remain substantial costs. Running the GPU producer
and CPU consumer serially also changes their scheduling and CPU frequency.
No governor or affinity setting was changed for these measurements.

A queue between the validated linear DMA adapter and CPU conversion allows
those tasks to overlap. It holds at most two buffers, does not leak frames,
and retains fixed output caps. In the first comparison, mean pinch intervals
fall from 66.70 ms to 35.44 ms for the shared GPU path. Adding the same queue
to the CPU path instead increases its mean interval from 40.61 to 60.53 ms.
The queue is useful at a specific boundary, not a general instruction to add
threads throughout the pipeline.

An extra-copy experiment exposed a separate bug in our diagnostic buffer pool.
GBM allocated 6,359,040 bytes with a 5,888-byte stride, but the pool retained
an unpadded configured size of 6,203,520 bytes. On release and reacquisition,
GStreamer's pool reset reduced the advertised buffer extent to that size while
leaving the padded video stride intact. The last visible pixel requires
6,358,896 bytes. Copying only the advertised bytes made CPU conversion read
outside the copied allocation and crash. GDB located the failure in row
unpacking; this was a probe crash, with no desktop or phone restart.

The pool now obtains its configured size from the actual linear GBM stride,
checks subsequent allocations against that layout, and returns that size in
its allocation query. A direct acquire/release regression passes on first
allocation but fails on the second acquisition before the fix. Afterward all
three acquisitions retain sufficient extent. The live copy experiment then
completes all 180 frames. It is slower and is not selected for integration.

| Corrected pool comparison | Steady mean | Pinch mean | Pinch 95th percentile |
| --- | ---: | ---: | ---: |
| CPU crop/scale, no extra queue | 42.44 ms | 37.70 ms | 49.87 ms |
| Shared GPU crop/scale, bounded consumer queue | 32.34 ms | 33.61 ms | 38.90 ms |
| Same GPU path plus a CPU memory copy | 39.64 ms | 48.96 ms | 61.13 ms |

Each row processes 180 frames. The synthetic copy control also completes
180 frames with four distinct retained buffers unchanged. Every GPU frame
has completion metadata, with no forced `glFinish()`. These comparisons are
bounded diagnostics, not sustained app, energy or thermal acceptance.

Before app integration, a synthetic pixel oracle found that the simple
`1 / zoom` shader did not reproduce Camera's even-aligned crop and aspect
ratio borders. The shader now uses integer crop margins and a destination
rectangle matching square-pixel `videoscale add-borders=true`. Coordinate
ramps and asymmetric color quadrants detect flips, channel swaps, incorrect
crop positions and border errors without camera images. The original shader
fails the narrow-border and 16:9 cases. All six corrected cases pass, including
fractional zoom, 8× zoom, front-sized input, and native 3992 × 3000 output at
1× and 2×. Every sampled channel differs from the oracle by at most one byte;
all border pixels are checked. Each case reaches EOS and tears down.

The corrected shader also passes a new 180-frame retained-buffer check and a
180-frame rear-camera run. However, the latest live pinch mean is 42.32 ms
(95th percentile 56.49 ms), with about 15.68 ms in CPU conversion and 25.74 ms
in encoding. This does not establish a sustained 30 fps improvement. The live
scene and encoder work are not controlled across these separate runs, and
the earlier 33.61 ms result must not be promised as application performance.

No Camera package or system generation changed. Chimera retains the same
boot, compositor, Phosh and WirePlumber processes; both video sources are
suspended, Camera is closed, and no system or user services failed. Crystal
remains unchanged. The prototype is retained for the next integration step:
negotiate preview/video/full-still sizes in one session, expose the applied
geometry to focus mapping, preserve the CPU fallback, and validate the actual
app before promoting it. The app's old-frame replay remains unresolved.

Flat artifacts retain the C/Nix source and exact build manifests. Relevant
prefixes are `oneplus8-camera-shared-gpu-{profile,cpu-profile,overlap,copy-fixed}`,
`oneplus8-camera-shared-gpu-pool-{red,green}`, and
`oneplus8-camera-shared-gpu-geometry-{red,green}`. The final timing and cleanup
receipts are `oneplus8-camera-shared-gpu-geometry-native.json` and
`oneplus8-camera-shared-gpu-geometry-postcheck.json`. The single
`oneplus8-camera-shared-gpu-current` GC root points to the corrected probe.

## GPU source-bin negotiation — 2026-09-28

The application integration exposes a second GStreamer boundary failure.
Before a GL context exists, `gldownload` returns empty caps for a downstream
fixed linear DMA format. This prevents the surrounding source bin from
linking, even though the device supports that layout. The new
`gldownload-linear-caps.patch` translates known fixed linear formats before
READY, retaining renderer validation once a context exists. Unknown and tiled
layouts remain rejected. This is separate from the earlier synchronization
metadata correction.

The isolated regression fails before the change and passes afterward for
AB24/RGBA and AR24/BGRA; both unknown and tiled negative cases pass. The
repository's standalone check now runs both boundary regressions. Both pass
on the host and Chimera, with fatal GLib criticals enabled. A six-frame native
smoke also completes RGB upload, GPU resize, linear DMA output and CPU RGB
conversion, then reaches EOS and NULL without warnings. It uses generated
frames and saves no pixels.

Full application integration is still experimental. The repository now keeps
`pkgs/snapshot-patches/gpu-crop-candidate.nix`, the source patch and the linear
DMA adapter. The package requires an explicitly supplied device-configured
Camera package, preserving its libcamera and PipeWire providers. It selects
the corrected GL library and plugin paths explicitly. `APERTURE_GL_CROP` and
`APERTURE_GL_RENDER_NODE` enable the trial; the default CPU source path stays
available. Automatic fallback after a GPU initialization failure is not yet
implemented.

The native candidate builds with all 34 Aperture and three UI tests passing
on the default CPU path. Its synthetic runner is retained in the package.
The host GPU fixture fails to link the camera wrapper with GLX/llvmpipe;
the trace identifies that software renderer explicitly. On Chimera, the GPU
fixture links and runs, but fails the pixel comparison after a smaller-input
restart. No actual camera or gallery image is involved.

The state trace shows the problem already exists on the initial stream:
an input that omits pixel aspect ratio negotiates `1/2147483647` upstream
of the shader. The computed destination rectangle collapses, so the crop
uniforms are never installed. The restarted coordinate ramp returns the
upper-left pixel everywhere. This is not evidence of a shader restart bug.

A controlled input preference chooses square pixels when unspecified while
retaining an alternative for explicitly non-square sources. With that
preference, the native-detail and smaller-input restart checks pass. The
focus-coordinate pixel checks also pass at 1×, 2× and 3.3×. The next assertion
reveals that the fixture expects an orientation TAG synchronously, although
it now crosses the processing queue. The fixture now waits with a deadline
for the observed orientation. Both corrections are in the source candidate;
the subsequent native build and fixture results are recorded below.

Neither phone's selected Camera or system generation has changed. Chimera
retains its boot, compositor, Phosh and WirePlumber processes, with no failed
services and 79% battery. The experimental app is staged for synthetic tests,
not selected as the desktop Camera. No performance gain or full application
acceptance is claimed from these controls.

Evidence in the flat artifacts directory: `oneplus8-camera-gldownload-caps`
red/green logs, `oneplus8-camera-gl-boundary-check` host/native builds and
logs, and `oneplus8-camera-gpu-plugin-native.log`. App evidence uses the
`oneplus8-camera-gpu-app` prefix: CPU regression, native build, package audit,
native test/state trace and native PAR control. The bounded state tracer is
`oneplus8-camera-gpu-state-trace.{c,nix}` and is for synthetic fixtures only.
Native ARM packages build on Ideal; plain local ARM builds otherwise run
through emulation. The first native build passed its tests but failed while
locating the test executable for packaging; that path is corrected, and its
failure log is retained separately.

## GPU still-capture transition — 2026-09-28

The rebuilt candidate with the PAR correction passes native input restart,
focus geometry and orientation. Its first full still capture fails with
`not-negotiated`: the extra source processing queue can deliver 320 × 240
preview frames after the downstream still branch requires 640 × 480. A
controlled run removes only that queue and completes photo-size changes,
preview/video crop comparisons, zoom reset, H.264 orientation and recording
mode changes. Repeating with the queue present and the same software-codec
restriction reproduces the failure.

The source candidate now keeps upload, shader, linear DMA output and final
conversion synchronous. Camerabin retains its own preview and capture
queues. The standalone queued throughput results above do not establish
performance for this different application pipeline; it needs a fresh live
measurement.

The first native controls accidentally selected `v4l2h264enc` during the
fixture's H.264 portion. Allocation failed on the unqualified Venus encoder,
and the kernel logged additional runtime-PM usage-count underflows. Chimera
did not reboot, its desktop processes stayed unchanged and no services
failed. These attempts are not hardware-encoder acceptance. Rank/creation
interposition did not reliably prevent factory selection, so it was replaced
with a positive GStreamer plugin loading list. The harness checks that the
hardware factories are absent and the required software codecs are present
before running. The fixture also explicitly disables hardware encoding.
This restriction applies to the synthetic test wrapper, not desktop Camera.

The queue-free control passes the full existing fixture on Chimera. Its log
still contains transient negotiation and metadata-discovery decoder warnings;
passing assertions do not make that a warning-free run. The source fixture
now additionally decodes both completed H.264 files through an explicit
software decoder to EOS, failing on error or timeout. The updated CPU
fixture passes. The rebuilt ARM package passes all 34 Aperture and three UI
tests. Its unmodified packaged fixture then passes on Chimera with GPU crop
enabled, software factories verified, fatal GLib criticals and no diagnostic
interposition. Both H.264 files decode fully to EOS. The metadata-discovery
warning remains; the explicit complete decode checks are distinct from it.

Flat evidence: `oneplus8-camera-gpu-app-native-par-test.log`,
`oneplus8-camera-gpu-app-native-queue-{control,software-control,whitelist-control,red}.log`,
`oneplus8-camera-gpu-app-queue-cpu-test.log`,
`oneplus8-camera-gpu-app-native-queue-green.log`, and the
`oneplus8-camera-gpu-app-native-queue-build` manifest and log. No real image
was captured by these generated-frame tests. No system generation, Camera
selection, desktop process or phone firmware changed.

The corrected package is `/nix/store/73l0jasadqb5rzl49ba1i8nrvr0zzrdw-snapshot-50.0`.
It is retained by the single `oneplus8-camera-gpu-app-current` local GC root.
The wrapper audit confirms the same configured camera providers and confines
the synthetic codec restriction to `camera-gpu-tests`.

A separate real Camera process opened on Chimera at 21:46:56 UTC as
`oneplus8-camera-gpu-app-preview.service`, PID 94883. Its GL context reports
freedreno / FD650 / OpenGL ES 3.2, and its mapped PipeWire plugin is the
configured `bja8iizsvlfs74924flf2hpgbvi3sl4s` provider. Recording setup reports
software H.264. The owner subsequently accepted the smoother zoom, working video and photo
capture, with recording pauses still present (details below). This is not a system-generation deployment;
Crystal remains unchanged. `oneplus8-camera-gpu-app-open.json` and
`oneplus8-camera-gpu-app-preview.log` retain the launch identity and status.

The live run subsequently reports late preview buffers and repeated
`pipewiresrc: buffer was not recycled` messages (537 by 21:50:59 UTC).
The source is negotiated at 3992 × 3000, and the still transition log shows
1400 × 1050 preview output. This is additional evidence at the real
PipeWire buffer boundary, absent from the appsrc/videotestsrc fixture. It
is not yet proof of a particular producer bug or of a performance gain.
The owner was actively checking focus and recording, so the app was left
running without interrupting capture. Promotion remains pending investigation of the recording stalls and source
recycling errors. The boot, desktop processes and
system generation are unchanged, and no services failed; see
`oneplus8-camera-gpu-app-live-status.json`.

The owner confirms that the GPU candidate has smoother zoom, working video
and photo capture, and no visible corruption. Brief recording pauses remain
even outside pinch gestures. This accepts the zoom interaction, not sustained
recording throughput or readiness for shared deployment.

The two completed clips contain 1,199 and 767 H.264 packets at 1436 × 1080.
Timestamps increase throughout each clip; median spacing is about 33.33 ms,
but each has a maximum gap near 332.33 ms. There are respectively 15 and 11
gaps over 200 ms. AAC timestamps remain continuous, with a maximum spacing
of 23.22 ms. The different scene, gesture patterns and clip lengths mean this
is not a controlled throughput comparison against the earlier CPU run.
`oneplus8-camera-gpu-app-recordings.{py,json}` records timing and metadata
only; no recording pixels or audio were exported.

A source-review lead for the next bounded test: `GstGLFilter` retains its
input with parent-buffer metadata until the GPU finishes. `gldownload`
waits on completion, then `gst_gl_dmabuf_buffer_unwrap()` copies remaining
metadata into the independently allocated linear output. Determine whether
that unnecessarily extends the lifetime of real PipeWire input buffers when
outputs are retained by Camera. A generated-frame lifetime test must prove
both early input release after completion and continued output validity
before changing metadata ownership. Do not remove references speculatively;
the repeated dequeue of an unrecycled buffer still needs explanation at
the PipeWire producer/consumer boundary.


## Completed GPU output retaining camera inputs — 2026-09-28

A generated-frame control reproduces excess input retention without opening a
camera. Eight input buffers feed 24 frames through upload, color conversion,
shader, linear DMA download and an appsink. Each input uses shared memory and
parent-buffer ownership, matching `pipewiresrc`. The test keeps the first
completed output, tears down the pipeline, then reacquires and overwrites every
available input allocation while checking that the retained output is unchanged.

The unmodified candidate returns only seven of eight input allocations. Removing
the completed output's input references in a diagnostic control returns all eight
and preserves the image. That control is evidence only: indiscriminately removing
parent metadata from a copied final output could discard necessary output-pool
ownership and is not the production implementation.

The candidate patch instead removes completed GL input dependencies at the DMA
unwrap boundary, before metadata is copied into the independently allocated
output. It does so only when the downloader has waited on a GL completion sync;
without that evidence, the references remain. Metadata already on the output
allocation is preserved. `gl-input-lifetime-check` keeps this regression with the
existing GL synchronization and caps checks. Both the patched diagnostic and the
permanent regression pass on Chimera: eight of eight inputs return, no input
parents remain on the output, and its original pixel values and full-image hash
survive source reuse. The GL synchronization and context-free caps checks also
pass (two checks, no failures). All three logs have no GStreamer warnings or
critical messages. The rebuilt application passes all 34 Aperture and three UI
tests on Ideal. Its packaged GPU capture fixture passes on Chimera, including
size transitions, focus/zoom, still captures, recording modes and complete H.264
decode checks. Hardware codec factories are verified absent from that fixture.
The existing transient negotiation and metadata-discovery decoder warnings
remain; a passing fixture does not make those logs warning-free.

The previous Camera process was closed gracefully after the owner's completed
captures to release the sensors. Neither handset's selected application, system
generation, desktop, firmware or cellular settings changed. The ownership defect
is proven; its contribution to the roughly 332 ms live gaps or repeated PipeWire
dequeues is not yet established.

Flat evidence: `oneplus8-camera-gpu-input-lifetime-{retain,release}.log` and
`oneplus8-camera-gpu-input-lifetime-results.json`; the diagnostic C source, Nix
expression and runner share that prefix. They use generated pixels only. The
permanent regression does not remove references itself. Patched evidence:
`oneplus8-camera-gpu-input-lifetime-green-{retain.log,results.json}`, plus
`oneplus8-camera-input-release-{glfilter-sync-check,gl-input-lifetime-check}.log`
and `oneplus8-camera-input-release-check-results.json`. The checks use native
ARM builds on Ideal and Chimera's Freedreno renderer.

The new app is `/nix/store/gh719gjxibglrp5c866mj0hdbiyj4kjp-snapshot-50.0`, using
`hpxf7f21sl0l97i4avz4lfca3nakllxi-gst-plugins-base-1.28.4` and the corresponding
linear DMA adapter. It replaces the single local candidate GC root. Native build
and fixture evidence uses `oneplus8-camera-gpu-app-input-release-build` and
`oneplus8-camera-gpu-app-input-release-native.log`.

The candidate opened on Chimera at 22:22:40 UTC as the same separate preview unit,
PID 96652. The revised library is mapped; the system generation and boot remain
unchanged, and no system or user services failed. The initial preview still logs
lateness, so no sustained-throughput claim is made. Live recording UAT is pending:
compare gentle movement without zoom against long pinches at the largest size
and 30 fps, then check playback and one photo. No user media is recorded by the
diagnostic runner. Crystal remains on its accepted application.

During the pending user comparison, the first completed 31.619-second clip has
736 video packets with increasing timestamps, a 33.33 ms median interval and
27 gaps over 200 ms (maximum 299 ms). A second short clip has 70 video packets
and four such gaps (maximum 299.334 ms). AAC remains continuous at about
23.22 ms. No source-recycling errors were logged through the first capture and
playback attempt. This supports the ownership correction, but the gaps remain;
it does not establish an improvement in sustained recording throughput.

The gallery's `GtkMediaFile` playback also selects `v4l2h264dec`, which fails its
buffer-pool allocation on `/dev/video15` with `EBUSY`. The same error appears in
the prior candidate's playback logs, so it predates this input-release change.
This is separate from file timestamp continuity and from the synthetic fixture's
successful explicit software decoding. Qualify the hardware decoder or provide
a scoped software playback fallback; do not treat that allocation failure as
proof that a saved recording is corrupt. The live app is left open while owner
feedback is pending. Timing evidence is
`oneplus8-camera-gpu-app-input-release-recordings.json`; status and playback
errors are in the matching preview log. No clip pixels or audio were exported.


## Camera gallery playback fallback — 2026-09-28

The owner confirms brief recording pauses remain and reports a black,
zero-duration gallery view after stopping recording; photos and the 1× preview
work. Both saved MP4 files have nonzero durations. Explicit software decoding
consumes all 736 and 70 frames and reaches EOF. FFmpeg's null-output muxer reports
three non-increasing output DTS warnings for the longer clip; no codec decode
error occurs. The unmodified packet timestamps remain strictly increasing.

A control uses the same candidate GStreamer libraries and plugin paths, sets only
`GST_PLUGIN_FEATURE_RANK=v4l2h264dec:NONE`, and plays the longer clip through
`playbin3` into non-rendering sinks. The hardware factory is present at rank zero;
`openh264dec` is selected and both streams reach EOS. This directly separates the
gallery's hardware buffer-allocation failure from the saved video's duration.
No media is exported or written by these decode controls.

`software-playback.nix` wraps Camera with that one decoder-rank override. It
preserves other feature ranks and routes both command-line and desktop D-Bus
activation through the wrapper. Recording encoder selection and GPU image
processing remain governed by their existing controls. The shared OnePlus 8
module selects this wrapper for both phones; both configuration evaluations
produce the same application derivation. The GPU candidate uses the same helper,
with an explicit unwrapped package for its library override. No Rust rebuild was
needed for this packaging change.

The wrapped GPU candidate is
`/nix/store/gxzbqqvr13bk6mxmhba3bdc56rv5fnz2-snapshot-50.0-software-playback`,
retaining the tested `gh719gjxibglrp5c866mj0hdbiyj4kjp` executable. It reopened on
Chimera at 22:34:04 UTC as PID 97553. Its environment confirms the decoder override,
and its revised GStreamer library is mapped. The prior candidate closed cleanly
with zero source-recycling errors over the whole run, although recording gaps
remain. No reboot, system switch or desktop/provider restart occurred, and no
services failed. The owner confirms that the existing recording now displays its duration, moving
video and sound. Crystal has not received this candidate.

Evidence: `oneplus8-camera-gpu-app-input-release-decode.json`,
`oneplus8-camera-playback-software-control.log`, and
`oneplus8-camera-gpu-app-software-playback-build.{json,log}`. The control checks
software decode and metadata only; gallery duration, moving video and sound are now owner-confirmed. The separate
recording pauses remain unresolved. Hardware H.264 decode and encode remain separate enablement
work, alongside the unresolved recording throughput gaps.

## Conversion pressure reproduces the source gaps — 2026-09-28

The gallery playback fix is owner-confirmed. Camera was closed gracefully for
bounded timing controls, then reopened on the same accepted candidate. No
encoder or conversion tuning was promoted, and neither system generation,
desktop, camera provider nor boot changed. Crystal remains unchanged.

A native probe re-encodes the same existing 736-frame test clip to a discard
sink with Camera's actual OpenH264 settings: medium complexity, 12 Mbps,
frame skipping disabled. The default single-slice configuration takes about
22.2 ms per frame at the median and 29.5 ms at the 95th percentile. A repeat
after the alternatives gives 22.3 / 29.7 ms. Two- and four-worker automatic
slicing are worse: median 65.0 and 47.4 ms, respectively. Total process CPU
time rises from about 28 seconds to 87–88 seconds. All four cases consume and
encode 736 frames with increasing output timestamps and reach EOS. The unused
AAC stream reports a missing decoder because this video-only control restricts
plugin discovery; the test does not process or export audio. These results do
not support changing encoder threading or lowering image quality.

A second probe isolates the current live rear-camera path, using the same
patched GStreamer base and linear DMA adapter as the candidate. Each run takes
180 frames at 3992 × 3000, optionally resizes to 1436 × 1080 on the GPU,
converts to I420 on CPU, and optionally encodes through a bounded two-buffer
recording queue. The shader samples the full frame at 1×; this is a throughput
control, not a new framing implementation. There is no GTK preview, gallery,
audio, muxer, file sink or frame mapping in the diagnostic callbacks. Hardware
codec factories are excluded. Every run reaches EOS and NULL with all 180
frames delivered and no GStreamer warnings.

| Live path | Mean output interval | Median CPU conversion | Largest source PTS gap |
| --- | ---: | ---: | ---: |
| Raw source to discard sink | 33.23 ms | — | 33.65 ms |
| GPU crop/resize, RGBA output | 32.74 ms | Passthrough | 33.46 ms |
| GPU crop/resize, CPU I420 conversion | 44.49 ms | 25.29 ms | 299.06 ms |
| I420 plus recording queue and software encoder | 35.09 ms | 19.43 ms | 298.81 ms |
| Same encoding path, repeated | 34.74 ms | 19.38 ms | 299.16 ms |

The recurring roughly 300 ms source timestamp holes can therefore be reproduced
without Camera's UI or pinch gestures. Conversion contributes enough delay to
make the source fall behind. This supports consumer pressure as a cause of this
class of gap; it does not yet explain why PipeWire/libcamera drops or replays
frames in that pattern, or attribute every actual-app pause to one element.
The repeated encoding run has one non-increasing source timestamp, so the
application's existing monotonic timestamp guard remains necessary. Successful
probe completion checks frame delivery, not monotonicity; the latter is reported
separately.

Two conversion workers initially reduce the median conversion to 11.02 ms and
remove the large PTS gaps. That improvement does not hold on repetition: median
conversion remains 11.79 ms, but its 95th percentile reaches 50.39 ms, mean output
interval grows to 42.16 ms, and eight large PTS gaps plus two non-increasing
timestamps return. Four workers are also worse. Scheduling, shared CPU/GPU
load and live scene complexity were not fixed, and no affinity, governor or
thermal policy was changed. Do not promote an isolated favorable run or infer
whole-phone energy use from the client process's CPU accounting.

The next optimization is the conversion/buffer boundary: preserve the verified
DMA lifetime and synchronization rules while reducing CPU format conversion
and overlap costs. GPU I420/NV12 output needs an explicit, validated plane and
stride layout; at this point the adapter accepts only linear RGBA.
Keep the accepted app until a candidate passes synthetic pixel/layout checks,
recording finalization, actual-app timing and physical capture/playback checks.
Hardware video encoding remains a separate qualification task.

Flat evidence: `oneplus8-camera-encode-throughput-*`,
`oneplus8-camera-live-throughput-*`, and
`oneplus8-camera-throughput-comparison.json`. C sources, native Ideal build
manifests and bounded runners are retained beside the timing logs. The first
live probe is `5acvpqfj026m109gaxqggxzpj6bl2ks0`; its otherwise identical
thread-count control is `f9qqcbdcxalq98ik6jylnr1cpw1skjz8`. No user image,
audio or encoded output was saved or exported by these probes.

## GPU I420 output: correct, but not faster yet — 2026-09-28

The experimental linear DMA adapter now supports three-plane I420 as well as
RGBA. Each I420 plane has its own linear R8 GBM allocation. Allocation respects
both the downstream alignment request and the renderer's stride requirements;
`GstVideoMeta` records the actual strides and offsets. The adapter validates
format, dimensions, plane count, memory type and extents before exposing the
buffer. Unknown and tiled layouts remain unsupported. Existing GL completion
and input-lifetime handling is unchanged.

The isolated `gldownload-planar-caps.patch` allows fixed linear planar caps to
use per-plane rendering instead of being transformed into a single RGBA import.
It is selected only by `glfilter-sync-check.nix`, not the application candidate.
The probes explicitly request GL I420 caps. Format-list negotiation, dynamic
application transitions and broader renderer support are not qualified by this
patch; this is an experiment, not an upstream-ready general negotiation fix.

`gl-yuv-dma-check.c` supplies synthetic RGBA ramps and compares every visible
output byte against GStreamer's CPU I420 BT709 converter, with a tolerance of
two. Both 646 × 482 and 1436 × 1080 pass 24 changing frames. After teardown, all
eight source buffers can be reacquired and overwritten while the retained
output's pixels and hash stay unchanged. The initial implementation reproduced
a negotiation failure and then alignment warnings; the final native package
passes without warnings. The packaged RGBA lifetime check and both existing GL
sync/caps tests also pass on Chimera's FD650 renderer. Native compilation uses
`-Wall -Wextra -Werror` for the custom checks; C and Nix formatting checks pass.

Live controls compare 180 rear frames at the same source/output dimensions and
medium-complexity OpenH264 settings as the earlier probe. All now explicitly
request BT709. Every case delivers all frames, reaches EOS and NULL, and has no
GStreamer warnings; timestamp quality is reported separately.

| Conversion and handoff | Mean output interval | Median encoder time | Process CPU time | Source gaps / stale PTS |
| --- | ---: | ---: | ---: | ---: |
| CPU I420, ordinary output memory | 32.58 ms | 31.58 ms | 10.969 s | 0 / 0 |
| GPU I420, direct DMA handoff | 42.78 ms | 36.51 ms | 10.992 s | 8 / 2 |
| GPU I420, deep copy to ordinary memory | 39.38 ms | 35.50 ms | 12.650 s | 5 / 1 |

CPU conversion takes 18.61 ms at the median. GPU conversion submission takes
2.10 ms, but that excludes asynchronous GPU completion, whose wait remains in
the download stage. A smaller submission time is not an end-to-end speedup.
The additional ordinary-memory copy takes 23.88 ms at the median and does not
beat the CPU baseline. That control allocates a deep copy per frame; it does not
rule out a pooled handoff. Scene, scheduling and shared device load were not
fixed, and these are individual bounded runs, not an energy comparison. The
latest CPU baseline also differs from earlier controls in explicit colorimetry.

Keep GPU I420 out of Camera for now. The next useful diagnostic should separate
calling-thread CPU work from waiting at the conversion/download/encoder boundary
before choosing another memory handoff. Hardware encoding remains separate work.
The accepted software-playback/GPU-crop app reopened on Chimera at 23:38:45 UTC
as PID 101403. No system switch, reboot or desktop/provider restart occurred;
Crystal was unchanged. No camera pixels, audio or encoded output were saved by
the live probes; synthetic pixel checks never opened a camera.

Evidence: `oneplus8-camera-yuv-*`,
`oneplus8-camera-live-throughput-yuv-{cpu-control,gpu,gpu-copy}.{json,log}` and
`oneplus8-camera-yuv-packaged-results.json`. The native regression package is
`/nix/store/pnl9skkycsbjga70hv0q42a9grsg60ri-glfilter-sync-check-1.28.4`.

## Cached coherent GPU output — 2026-09-28 Eastern

The next timing probe records both elapsed time and calling-thread CPU time at
each element, rejecting samples whose entry/exit thread changes. The difference
includes blocking, preemption and work on other threads; it is not a direct GPU
execution measurement. Core samples likewise show only entry/exit placement,
not complete residency or clock history. In a representative CPU-conversion
control, conversion takes 19.39 ms elapsed / 18.83 ms CPU at the median, and
encoding takes 32.16 / 30.14 ms. Download takes 12.32 ms elapsed but only 0.15 ms
on the calling CPU thread. Encoding dominates the direct I420 path as well;
moving to GStreamer's normal readback path or adding a deep CPU copy does not
resolve the throughput problem.

Pinned Mesa 26.1.4's Freedreno allocation path normally requests write-combined
objects, selecting cached coherent objects for eligible staging allocations.
Its `msm_device_new()` probes actual hardware support with a small allocation;
driver version alone is insufficient. The experimental adapter now has an
explicit `cpu-cached` property, disabled by default. It requires the MSM DRM
driver and successful `MSM_BO_CACHED_COHERENT` allocations, exports those objects
as DMA buffers and retains the already-validated linear plane layout. Unsupported
devices fail this explicit request instead of silently changing the measured
cache mode. No synchronization wait, stride check or lifetime rule is removed.

The pinned libdrm header lacks the flag, so the adapter supplies its published
Linux UAPI value behind an `#ifndef`. The runtime allocation still determines
support. Reference implementation inspected locally: Mesa 26.1.4
`freedreno_resource.c:realloc_bo`, `msm_bo.c:new_handle` and
`msm_device.c:msm_device_new`. The allocation flag is defined in the
[Linux MSM UAPI](https://github.com/torvalds/linux/blob/master/include/uapi/drm/msm_drm.h).

Chimera accepts these allocations. Both cached and default RGBA lifetime checks
pass, as do the cached/default I420 pixel-oracle checks at both sizes and the two
existing sync/caps checks. Each retained image survives complete source-pool
reuse. All five packaged invocations finish without warnings on FD650, using
`/nix/store/b1i13b1xb8lg52pvirbgwzrm4iqp2lg4-glfilter-sync-check-1.28.4`.

Each following live run delivers 180 frames to a discard sink, with the same
medium-complexity software encoder, fixed dimensions and explicit BT709. The
baseline runs are interleaved between the cached runs. All reach EOS and NULL
without warnings; no media is saved by these controls.

| Path | Mean output interval | Median conversion CPU | Median encoder CPU | Source gaps / stale PTS |
| --- | ---: | ---: | ---: | ---: |
| Cached RGBA, CPU I420 conversion | 32.26 ms | 14.52 ms | 29.72 ms | 0 / 0 |
| Default RGBA baseline | 34.55 ms | 18.54 ms | 29.77 ms | 2 / 1 |
| Cached RGBA repeat | 33.28 ms | 15.52 ms | 29.79 ms | 0 / 0 |
| Cached GPU I420 | 32.46 ms | 0.24 ms submission | 30.14 ms | 0 / 0 |
| Default GPU I420 baseline | 35.51 ms | 0.27 ms submission | 32.04 ms | 1 / 0 |
| Cached GPU I420 repeat | 32.45 ms | 0.27 ms submission | 29.90 ms | 0 / 0 |

These controls support trying cached buffers in the application. They do not
prove that every pause is fixed: scene/load/frequency are uncontrolled, startup
and some individual frame intervals remain long, and a mean below 33.33 ms can
reflect draining buffered frames. No governor, affinity or thermal policy was
changed. Preserve the timestamp guard. Whole-device energy and long recording
behavior remain unmeasured.

The application candidate exposes the cache option through
`APERTURE_GL_CPU_CACHED=1`, retaining the existing RGBA crop/output and capture
transitions. GPU I420 stays a separate experiment until dynamic app negotiation
and full-resolution still capture are qualified. Evidence is in
`oneplus8-camera-cached-memory-comparison.json`,
`oneplus8-camera-live-throughput-{thread,core,cached}-*`,
`oneplus8-camera-yuv-cached.{json,log}` and the packaged check results. The native
app candidate and physical recording comparison complete the next integration
step for this cache option.

The native application build passes 34 Aperture and three UI tests. On Chimera,
its packaged capture fixture also passes with cached buffers enabled and hardware
codec factories verified absent. It exercises zoom/focus geometry, source-size
changes, photos, recording finalization and complete software decoding of both
H.264 outputs. This fixture uses small generated frames; the real sensor's
full-resolution photo and recording behavior still need the owner's check.
The same diagnostic messages occur in the earlier accepted
fixture: transient negotiation and metadata-discovery decoder errors remain,
with no critical messages. Do not describe this broader fixture as warning-free.

The opt-in app opened on Chimera at 2026-09-29 00:10:38 UTC, PID 103731, using
`/nix/store/zhkkbqxlaps0ldfbm9kn1lkx7qdwl472-snapshot-50.0-software-playback`
and executable `vnxyjm3m88m3kd8c4f1cc0vhdkc998i1`. The process maps the new
`zmcshn3n45nqkqw50v6ncrnxnmy0qnkg` allocator, has the cache option enabled,
and retains the accepted software H.264 playback override. The initial health
receipt was premature: the completed startup log reports `EGL_BAD_ALLOC` during
DMA import at 00:10:39 UTC, followed by a source-stream error. At 00:16:51 UTC,
the process crashes with SIGSEGV during teardown. No core was generated. The
owner reported Camera had disappeared before completing the requested check.
This candidate therefore fails application acceptance despite its passing
small-frame fixtures and fixed-size throughput controls.

The same package reopened at 00:19:19 UTC as PID 104128 with cached allocation
disabled. GPU crop/zoom and software playback remain enabled; no reboot or
system-generation change occurred. Crystal is unchanged. Cancel the cached
performance comparison until allocation is corrected and qualified. The
owner's earlier duration/video/sound confirmation applies to the playback fix,
not this cache optimization. Recording pauses and the roadmap remain open.

The first source-level lead is backing-object size: cached allocation currently
uses visible stride times height, while Freedreno's linear texture layout rounds
height up to four rows to allow GPU overfetch. Its imported-object path rejects
objects smaller than the resulting layout. The original GBM allocation includes
that tail space; page rounding can hide the omission at some test dimensions.
This is a hypothesis for the observed failure, not yet a reproduced diagnosis.
Next compare actual exported GBM allocation size against visible plane size,
and add odd-height/full-resolution generated-frame import and teardown coverage
before another live cached trial. Do not hardcode a guessed padding amount.
Additional receipts: `oneplus8-camera-gpu-app-cached-*`,
`oneplus8-camera-cached-health.json` and `oneplus8-camera-gpu-app-open.json`.


## Cached allocation import regression — 2026-09-28 Eastern

`linear-dma-import-check` now reproduces the allocation defect without opening a
camera, rendering pixels, or restarting the current Camera application. It asks
the actual adapter for its pool, acquires its buffers, queries each exported
backing-object size, and imports each plane as an EGL image. RGBA and I420 cover
seven sizes, including heights that are not multiples of four and a
3992 × 3000 full-resolution case: 28 plane imports per allocation mode.

With the old allocator, all ordinary imports pass. Six cached plane imports
fail with `EGL_BAD_ALLOC`; Freedreno's layout diagnostic explicitly reports
undersized backing objects. For example, the 646 × 482 RGBA object has 1,359,872
bytes, while the import requires 1,362,944. Other cached imports succeed only
because page rounding happens to supply enough slack. Comparing against GBM's
full backing size is stricter than the immediate EGL import requirement: GBM
also rounds allocations into size buckets, so some imports succeed despite
having less backing than the corresponding GBM allocation.

The fix preserves the complete size of the GBM reference allocation when
requesting the cached MSM object. It discovers that size through the DMA-buf
file descriptor, as documented by the
[Linux DMA-buf userspace interface](https://docs.kernel.org/driver-api/dma-buf.html#userspace-interface-notes).
Visible plane sizes, strides, video metadata, completion waits and source-buffer
ownership stay unchanged. The default allocator is unchanged. There is no
hardcoded GPU tail-padding guess and no fallback to another cache mode.

After the fix, both modes pass all 28 imports and release their pools cleanly.
The formatted packaged regression also passes both modes without warnings or
critical messages, with `G_DEBUG=fatal-criticals`, using
`/nix/store/f4gxxp8m3yi4p233r5xlgpbz6js651vs-glfilter-sync-check-1.28.4`.
The direct before/after runs consumed about 150–190 ms of CPU each. These are
allocation/import checks, not frame-rendering or capture tests. The fixed
application still needs its build and full camera transition checks before
another cached performance comparison. The current non-cached app remains
open; Crystal is unchanged.

Receipts: `oneplus8-camera-allocation-before.json`, `allocation-after.json`,
`allocation-packaged-results.json` and their per-mode logs (all filenames carry
the `oneplus8-camera-` prefix). The application build uses
`oneplus8-camera-gpu-app-allocation-fixed-build.{json,log}`. The broader roadmap
remains open. Separately, inspect and regression-test GStreamer's error cleanup:
the failed import triggered an assertion and a later teardown crash, so handling
future import failures cleanly remains a requirement even after fixing allocation.

The source-lifetime fixture now renders 646 × 482 RGBA, a size that requires
GPU tail padding beyond page-rounding slack. With the corrected allocator,
ordinary and cached rendering both retain the first output unchanged while
all eight source buffers are recycled and overwritten. The two existing
sync/caps tests and both I420 pixel-oracle modes also pass without warnings.
These five invocations use packaged check
`/nix/store/658crmvikswlkvkrg08b0n588drccv7h-glfilter-sync-check-1.28.4`;
receipts are `oneplus8-camera-allocation-render-results.json` and per-check logs.
Both real camera sources were suspended before these bounded synthetic checks;
the current Camera window was neither closed nor replaced. Launch receipts now
also observe five seconds of startup diagnostics and explicitly mark capture
as unverified, rather than treating loaded libraries as preview readiness.

The corrected native Camera build passes all 34 Aperture and three UI tests.
Its actual Chimera capture fixture passes with cached allocation enabled,
software-only codec factories, photo/recording transitions and full decoding of
its generated H.264 outputs. It retains 10 previously observed diagnostic
messages and adds none; three transient error messages from the earlier fixture
are absent in this run. This is still not a warning-free fixture or a substitute
for native-resolution physical capture acceptance.

After confirming the real sources were suspended, the idle Camera instance
exited gracefully and the corrected candidate opened at 00:39:51 UTC as PID
105829: wrapper `piwjp4ssxv1bhk2a7l6zk9skp1v3gfqy`, executable
`vb6zf87asdb1gng2wvji7rlwm02hnyph`, allocator configured as
`jnxwkyyp1n6cqcccp6v2h2hrvrza6nnr`. The cache flag and software-playback override
are retained. No startup errors or failed services; boot and system generation
are unchanged. The GPU adapter is not yet mapped while the app is idle/in its
gallery, so live allocator activation remains to be verified when preview
starts. The owner's rear recording/playback and photo check is pending, without
a timed window. Crystal remains unchanged. Receipts:
`oneplus8-camera-allocation-health.json`, `allocation-fixture-warnings.json`,
`gpu-app-allocation-fixed-native.log`, `gpu-app-open.json` and the build logs.

## Corrected cached-buffer owner check — 2026-09-28 Eastern

The owner reports: pauses remain, captures work. The same candidate process
continues running, and `/proc/105829/maps` now confirms the corrected
`jnxwkyyp1n6cqcccp6v2h2hrvrza6nnr` allocator was loaded. No EGL import error,
critical assertion, or reboot occurred during this check. A camera-switch
request during recording was rejected by the existing capture-state guard.

Metadata inspection of the saved rear clip finds 17.736 seconds, 1436 × 1080,
416 H.264 packets (about 23.45 fps), 15 timestamp gaps over 100 ms, and a maximum
gap of 299.333 ms. Timestamps remain increasing. Its 763 AAC packets have
continuous timing at about 23.22 ms each. The short front clip also has gaps up
to 299 ms. Only packet/container metadata was read; no image/audio content was
exported. Receipt: `oneplus8-camera-allocation-owner-clips.json`. This confirms
that allocation correctness and successful playback have not resolved pacing.

The next performance experiment is opt-in GPU I420 output, previously exercised
only in fixed-size controls. Add actual application negotiation, source-format
assertions, still-size changes and recording transitions before a live trial.
The import-error cleanup issue remains tracked separately; its fault-injection
test has not yet been implemented. The current cached RGBA app stays available.

## GPU I420 application candidate — 2026-09-29

The opt-in `APERTURE_GL_YUV` path adds GPU color conversion after the existing
RGBA crop/resize pass and negotiates explicit BT709 I420 before the linear DMA
adapter. Video capture receives I420 directly; the final source-side CPU
converter is omitted in this mode. The existing RGBA path remains available.
The standalone candidate includes the previously tested planar-download caps
patch. Still-photo caps explicitly request RGB/sRGB before JPEG encoding so
limited-range BT709 video samples are not misinterpreted as JPEG YCbCr.

The native reference build fails the new assertion requiring actual I420 caps
at the adapter and raw source: it still delivers RGBA. This is the RED result.
The earlier x86 host attempt failed AMD DMA negotiation before the assertion
and is not counted as a regression result.

Initial native rendering exposed a test-reference problem. Tracing confirmed
correct crop uniforms and input dimensions, but RGB values change across YUV
conversion. At one synthetic gradient sample, original RGB was
`[111, 112, 199]`, returned GPU RGB was `[110, 108, 196]`, and an independent CPU
RGB → BT709 I420 → RGB conversion produced `[110, 109, 194]`. The fixture now
uses that CPU color reference for smooth-ramp samples and aligned checkerboard
blocks. A later gradient sample differed by three RGB levels from the CPU
reference, exceeding the original RGB-only bound.

The separate planar pixel oracle retains its two-level Y/U/V error bound.
The geometry fixture propagates that bound through inverse limited-range BT709:
ceil(2 × (1.164 + 1.793)) = 6 red levels, 4 green levels and 7 blue levels.
The original RGB-path tolerance and checkerboard-detail bound remain unchanged.
This accounts for color quantization rather than assuming lossless RGB across
4:2:0 YUV; it does not establish bit-identical rendering.

A separate generated-color JPEG control reproduced a real color defect:
feeding video YUV directly to JPEG produced `[111, 105, 180]`, versus the CPU
preview reference `[110, 109, 194]`. Explicit sRGB conversion before JPEG gives
`[109, 109, 194]`, reducing the maximum channel difference from 14 to 1.
The application now requests that representation for stills, and the fixture
uses the real photo-configuration method and asserts those caps. Full saved
JPEG and decoded-video comparisons remain enabled.

The final native build passes 34 Aperture and three UI tests. Its actual
Chimera capture fixture passes with cached GPU I420 enabled, and the RGBA
fallback passes as well. These synthetic fixtures verify zoom, focus geometry,
source-size changes, still sizes, decoded JPEG comparisons and full generated
H.264 decoding with hardware codec factories explicitly absent.

The I420 fixture retains 13 known diagnostic messages, including transient
negotiation/discoverer errors also seen in the RGBA control; it is not warning-
free. No critical assertions or EGL import failures occurred. The caps payload
in one existing negotiation warning changes from RGBA to I420/BT709. Receipts
are `oneplus8-camera-gpu-yuv-still-native.log`,
`oneplus8-camera-gpu-yuv-rgba-fallback-native.log` and
`oneplus8-camera-gpu-yuv-fixture-warnings.json`.
The idle Camera exited gracefully before synthetic testing; no real camera
frames were captured by those fixtures. Neither system generation nor Crystal
was changed. Evidence uses the `oneplus8-camera-gpu-yuv-` prefix in the flat
artifacts directory; `oneplus8-camera-yuv-reference.json` and
`oneplus8-camera-yuv-jpeg-reference.json` retain the independent color controls.
Physical pacing and color acceptance remain open.

The candidate opened on Chimera at 07:27:47 UTC, PID 113797: wrapper
`vfp8cwyrdxk1p6x26plhsdmshjljjcxa`, executable
`1wmwvnx7ldz9rbn1m809sx6pbf7h90mv`, base
`xk6rfn5rhbnq48v7yx9j225xd5cpvi6l`, cached allocator
`k11k3h3cgbsrnvn2pazf5zibm9vc6y0a`. GPU crop, cached allocation and GPU I420
are enabled; software playback remains selected. Startup is clean, with the
same boot and system generation. The owner recording/playback/photo check is
pending without a timed window; improved pacing and physical color quality
are not yet claimed. Crystal remains unchanged. See
`oneplus8-camera-gpu-yuv-health.json` and `gpu-yuv-progress.json` in artifacts.


## GPU I420 accepted on Chimera — 2026-09-29

The owner completed the rear-camera recording, long-pinch, playback and photo
check and reported: “Smoother; colors and captures work.” This accepts the
physical result on Chimera; Crystal still needs the shared update and its own
check.

Metadata from the two longer recordings supports the improvement. At
1436 × 1080, the 19.496 second clip has 584 video packets and the 17.205 second
clip has 516: both average about 30 fps, with maximum frame gaps of 66.334 ms
and no gaps over 100 ms. Two shorter recordings still include gaps up to
299 ms. Audio packet timing is continuous in all four. This is a meaningful
pacing improvement, not a claim that every pause is resolved. Only stream and
packet metadata was read; no images or audio were exported. See
`oneplus8-camera-gpu-yuv-owner-clips.json` in the flat artifacts directory.

The shared GPU configuration now selects this same tested Camera executable,
GStreamer base and cached DMA allocator, with GPU crop/resize and BT709 I420
conversion enabled by the normal launcher. D-Bus activation uses that launcher
as well. CPU processing configurations retain their existing capture path.
Still photos keep explicit RGB/sRGB conversion before JPEG. The software
playback workaround remains; this does not enable hardware video encoding.

The import-error cleanup fault-injection work and remaining frame pacing are
separate open reliability tasks. The camera roadmap is not complete.


Shared rollout completed on 2026-09-29 at about 07:47 UTC. Commit `bf772185`
was fast-forwarded and pushed to master. Both configured app outputs are
`7mgfv60pn5nhzj43m6h14wy9jvr40diz`, wrapping the physically accepted executable
`1wmwvnx7ldz9rbn1m809sx6pbf7h90mv`. Worktree and master evaluations agree.
Chimera now runs system `b1s87cv1ib6cay76f9x06ydvkk3dn15d`; Crystal runs
`xcramlhw3rax9lb80bfm3b233d31v7mb`. Activation completed without reboot,
Phosh restart or WirePlumber restart, and neither phone has failed system or
user services. The kernel, initrd, root policy, fingerprint configuration,
other apps, audio services and each handset's calibration match the retained
systems. D-Bus Camera activation on both phones resolves to the shared GPU
launcher. Crystal's physical check remains pending.

Build, configuration audit, activation and launch evidence is saved under
`oneplus8-camera-gpu-yuv-shared-` in the existing flat artifacts directory.


## Selfie mirroring and preview brightness — 2026-09-29

Crystal's owner accepted the shared GPU update: both cameras, video, audio and
photos work with smoother motion. They requested a front-camera mirror option
for preview and saved selfies, and reported darker selfie video playback.

Camera now has a persistent **Mirror Selfies** preference, enabled by default.
It controls the front preview and the standard orientation metadata of saved
JPEGs and videos together. Rear capture is unchanged. The transform reflects
the displayed image after mounting/device rotation; pure tests cover all eight
rotation/reflection combinations. Preview rotation and focus mapping retain
separate mirror handling, avoiding a double reflection. The preference is
unavailable during recording, like the existing recording options.

The brightness discrepancy reproduces without a sensor or user images. A
constant sRGB gray of 128, converted to I420 and incorrectly labelled BT709,
renders as 140 through gtk4paintablesink but 128 through Camera's GtkMediaFile
playback. Preserve the source sRGB transfer function with limited-range BT709
matrix/primaries (`2:3:7:1`), and both paths render 128. GL matrix conversion
does not itself convert the source tone response. This corrects the label;
there is no exposure or brightness boost. Native capture checks assert the
transfer function both at raw I420 output and in the saved H.264 stream.

The generated playback fixture also verifies that GtkMediaFile honors a
mirrored MP4 display matrix: asymmetric bars swap left/right as expected.
Its reproducible source and runner are `oneplus8-camera-preview-playback-check.c`
and `oneplus8-camera-preview-playback-run.sh` in the flat artifacts directory.
Run the latter with the existing `oneplus8-camera-gpu-app-shell.nix`; generated
media stays in tmpfs and is deleted after the check. The receipt is
`oneplus8-camera-selfie-preview-playback.log`. This establishes the rendering
cause and mirror support; a real-scene brightness comparison is still needed.

### DMA import failure cleanup

The GStreamer GL DMA pool previously asserted or leaked acquired buffers for
malformed producer metadata/memory or failed EGL imports. It also converted
producer flushing into a generic error. Stopping then starting an empty pool
reused a freed image-cache pointer; AddressSanitizer reproduced the use-after-
free. The patch now returns buffers through common cleanup, rejects failed
imports before allocator setup, preserves flow returns, clears the released
cache pointer and releases retained caps at finalization.

The standalone `gl-dmabuf-failure-check.nix` compiles the real private pool and
cache with AddressSanitizer. Six cases fail before the fix and pass afterward,
on the host and natively on Chimera, each through three activation cycles.
Weak notifications verify producer-buffer and caps lifetimes. LeakSanitizer is
disabled for process-global EGL allocations; invalid-access checks remain on.
These fixtures use deliberately invalid generated buffers, without opening
cameras or hardware codecs. They do not prove recovery from every GPU failure.
Evidence uses the `oneplus8-camera-dmabuf-` prefix in artifacts.

The combined native app build passes 35 Aperture tests and three UI tests.
The full capture fixture passes on Chimera with cached GPU I420 and with the
RGBA fallback. It verifies real saved JPEG/MP4 mirror tags, unchanged rear
orientation, decoded capture geometry and preserved video transfer metadata.
The I420 warning categories and counts match the accepted baseline, including
known transient negotiation/discoverer diagnostics; no new critical assertion
or import failure appears. See `oneplus8-camera-selfie-native-test.log`,
`oneplus8-camera-selfie-rgba-native-test.log` and
`oneplus8-camera-selfie-fixture-warnings.json`.

Physical mirror/brightness acceptance is pending. The broader camera roadmap,
including hardware encoding and further quality/detail work, remains open.


Commit `2c7cda73` is merged into master. The candidate wrapper
`8dyq8422qh8b0xa5x83m25q24bryqdji`, executable
`r20g291714rpk0v790sqms1s8w634mn4`, and GStreamer base
`j77sdrfzrmfknizzgg7kv2a3rgqslqqw` opened on Chimera at 08:21 UTC as
PID 118267. Its startup has no critical or bus error. The existing system and
boot remain active; the candidate is an app-only trial. A no-deadline physical
mirror/brightness comparison is pending. Crystal's installed app is unchanged.
The launch receipt is `oneplus8-camera-selfie-chimera-open.json` in artifacts.


Both shared system outputs are built and audited: Chimera
`dc8pcxqkbpwcgfqmvcj7s1bg267vszw5`, Crystal
`8a98cn45ww54d6n8mnx3l6ws1xk5vmk4`. Master and worktree evaluations match,
and both select the same app wrapper. The audit preserves each phone's kernel,
initrd, encrypted-root policy, fingerprint stack, other apps, audio services,
camera providers and per-device calibration. These systems are prepared for
promotion after the physical comparison, not yet activated.


The owner accepted Chimera's physical comparison: “Mirroring and brightness
match.” The same shared outputs were then activated and retained on both
phones at about 08:27 UTC. Normal D-Bus activation launches the tested
executable: Chimera PID 120658, Crystal PID 21118. Both remain on their previous
boots with unchanged Phosh and WirePlumber processes, no failed services and
no Camera startup error. Crystal's allocator was not yet mapped in the first
five-second launch sample; the subsequent check verifies it without restarting
the app. Startup alone is not a capture check. Crystal has a no-deadline front-preview,
photo and video comparison pending. The retained launch and activation
receipts use `oneplus8-camera-selfie-{chimera,crystal}-` in artifacts.

The existing host GC roots for both current phone systems and the camera app
now point to these outputs; no additional backup tree was created.


Crystal's owner then confirmed: “Crystal: mirroring and brightness match.”
This accepts the front preview, saved photo and video brightness/mirroring on
both handsets. The shared update is retained; no further physical check for
this slice is pending. Hardware encoding and the broader camera quality and
pacing roadmap remain separate open work.


The first real-camera GPU NV12 trial failed live-preview color acceptance.
A generated-pixel test reproduces corruption in GTK's direct NV12 external
texture import while CPU reads remain correct. A preview-only, separate-plane
GPU import/conversion passes its device color regression and generated
15/30 fps recording checks; encoding retains NV12. The owner confirms normal
preview colors, apart from a pre-existing slight green tint, but rear recording
and zoom cause a device reset. Physical 30 fps acceptance fails. The encoder
fixture omitted the real display branch; a combined diagnostic is being added. See
[the Venus investigation](../oneplus8-venus/README.md#nv12-preview-import-failure)
for the boundary evidence. Normal I420 Camera remains unchanged.

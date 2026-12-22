# OnePlus 8 Android camera bridge

The shared OnePlus 8 module includes the Android camera bridge when
`mobile.androidApps.enable` is enabled. The camera option can override
that default for an individual configuration.

## Image and device boundaries

The ARM32 external HAL is built from pinned public Android 13 sources and linked
against the qualified public image pair. It preserves the inherited 3.4 class
layouts used by the installed 3.5/3.6 libraries. The same image-qualified
overlay includes the camera XML and the 32- and 64-bit GBM allocator modules.
For Camera2 JPEG buffers, both modules map the requested byte capacity to a
linear R8 texture with rows up to 4096 bytes wide. Android retains the original
one-row byte extent and the JPEG footer offset across DMA-BUF import.
Android sources and link libraries stay on the builder.
Unqualified image changes disable only owned overlay files. Conflicting user or
writable-layer overrides are preserved and reported.

For a JPEG allocation check, the camera adapter’s `gralloc.probes` output
contains `lib/blob-probe` (ARM32) and `lib64/blob-probe` (AArch64).
Run both inside Android. Each writes, transfers and verifies a 64-byte buffer
and the 2,680,914-, 16,588,800- and 23,952,000-byte camera buffers.

The exact-kernel loopback module must match its source version and ELF build ID. Its
private relays are video42 (`AndroidRearCamera`) and video43
(`AndroidFrontCamera`). Host nodes stay root:video 0660. Android receives separate
cameraserver:camera aliases; physical camera nodes are never exposed. A warm
change of compiled relay modes needs a controlled unload at reference count
zero before preparation. A reboot also loads the matching module. Preparation never silently
replaces an unrelated loaded module.

## Capture and focus ownership

Two event watchers sleep in poll while idle. The demand controller owns one
physical producer and awaits its complete release before selecting the other
sensor. Consumer close, watcher failure and service stop all release capture.
Neither watcher nor supervisor reads or saves image pixels.

The default preview path is libcamera through the existing PipeWire camera node, full-field RGBA,
GPU resize/color conversion, 1280×960 MJPEG at 15 fps, v4l2loopback, then Android
Camera2. Full sensor output avoids the tight crop caused by requesting a small
sensor mode directly. Android mounting metadata rotates the delivered image.
The accepted legacy GPU allocator remains required for preview-buffer import.

Rear AF commands use bounded 64-byte SOCK_SEQPACKET messages over the private
`/dev/mobile-camera/rear.sock` mount. The producer checks peer credentials,
resolves the configured PipeWire camera to its immutable object serial, maps
Android sensor regions through completed ScalerCrop geometry, and submits native
AF controls. Only matching command cookies and current selection/stream
generations acknowledge focus. Continuous START maps to native Auto for a real
focus lock; CANCEL restores continuous AF. The front camera is fixed-focus and
advertises OFF only. No success is fabricated for an unacknowledged request.

Camera2 characteristics, capture results, and JPEG EXIF report the fixed optics
from the OnePlus 8 module configuration. The main lens is 4.745 mm at f/1.75
and the front lens is 3.74 mm at f/2.45.

With rear video modes enabled, Camera2 supports centered digital zoom from 1×
to 4×. Pinch the stock Camera viewfinder to adjust it. The persistent 1×
button identifies the rear lens. At 4×, a 1280×960 rear JPEG captured from a
sensor test pattern matched the center 320×240 pixels of the 1× photo enlarged
to the same output size.

Signal ScannerView21 at upstream revision
`db06ef04799796836b773164b49e018f5ec87dc9` has no tap gesture handler. The bridge
can honor Camera2 focus requests, but Signal QR tap-to-focus needs a separate app
change. Keep the installed signed Signal app and its account data intact; its QR
scanner uses continuous autofocus.

## Qualification status

The accepted master rear-only implementation on 2026-10-18 restored Signal QR
linking, upright preview and repeated scanner opens. The current development
candidate exposes front and rear cameras and forwards focus controls. Both native
relays passed 45-frame tests with usage events 0 → 1 → 0 and no saved pixels.
The native focus transport acknowledged continuous mode, a regional scan and
cancellation; that test scene returned a real failure rather than simulated
success. On the test handset, front/rear switching kept both previews upright and the
Signal scanner opened repeatedly.
Android Camera2 delivered 192 front frames with fixed-focus state and, against
owner-positioned lit text, 195 rear frames with scanning followed by a real
focused-and-locked result. The owner also confirmed Signal regular-camera taps sharpen the selected text
and an object at another distance while preview remains moving. These are
bounded hardware checks, not blanket qualification of every Android camera app.

The canary caught two integration errors: Android first-stage init must create
`/dev/socket` itself, so the control mount lives outside that directory; and media
accepts PipeWire node names while camera controls require object serials. An
unresponsive-core regression also verifies camera lookup exits at one absolute
three-second deadline instead of hanging startup.

Further qualification includes native/Android camera coexistence, rotation,
Signal video calls, suspend/resume and idle power. This work does not qualify all
Android camera applications or replace native Camera.

## Rear video modes

The OnePlus 8 rear streaming camera with GPU processing and factory lens
shading advertises 1920×1080 and 3840×2160 at 30 and 60 fps by default.
Other camera profiles default to disabling these two modes. Set
`mobile.oneplus8.waydroidCamera.rearFhdFps` and `rearUhdFps` independently
to 0 (disabled), 30, or 60 (both rates). Changing the enabled modes changes
the exact-kernel loopback module. Replace it while the container is stopped
and the relays are idle.

With a video mode enabled, Camera2 enumerates discrete sizes and intervals from
the rear loopback. Its 1280×960 preview still requests full-field capture at 15
fps. For a 16:9 stream the producer requests the negotiated size and cadence
from PipeWire. When that camera advertises the exact native NV12 mode with
limited BT.709 matrix and primaries and sRGB transfer, the producer writes its
visible Y and UV planes to the NV12 loopback. It honors padded strides and uses
one write per frame. An RGB-only source takes the GL conversion path. Android
copies full-sized video directly into the client's YUV layout and scales a
smaller preview separately. JPEG and privacy patterns use an intermediate
buffer. The rear client usage event includes dimensions and rate so the demand supervisor
releases and reopens the producer when Android changes streams. By default the front relay
captures 1280×960 MJPEG at 15 fps. The recording configuration also offers
a scaled 640×480 output for Android apps that request standard definition.

Set `mobile.oneplus8.waydroidCamera.rearStill` to enable a 3992×3000 JPEG
on the GPU camera stack with at least one planar rear video mode enabled.
Camera2 exposes the full 3992×3000 frame and an exact 4:3 JPEG at
3992×2994. The stock Camera saved the latter on the test handset, up from
1280×960. The 4:3 crop removes six rows. A full-size JPEG and companion
preview share the binned rear sensor input at 15 fps. The existing 4:3 preview and the 1080p and 4K recording modes
retain their own source selections. The rear sensor active array for Android
becomes 3992×3000 and also supplies the zoom and focus coordinate system.
At maximum pinch, the factory app reported 3.989×. Its test-pattern JPEG
differed from the enlarged central quarter of the 1× photo by 0.057% mean
absolute pixel error, compared with 14.63% against the full image.
Returning to the stock video shutter produced a fully decoded 2160×3840
portrait AVC clip at 56.41 fps with 4K60 selected on Performance.

The opt-in `mobile.oneplus8.waydroidCamera.frontVideo` switches the private
front relay to NV12. Its modes include full-field 640×480 and 1280×960 at
15 fps, 1920×1080 at 30 fps and 2320×1748 at 30 fps. The front camcorder
profiles include SD and 1080p. These modes require the matching loopback,
producer, demand watcher, camera HAL and media profiles. Enable at least one
rear video mode, hardware encoding and the GPU camera stack with this option.

On Power Saver, the factory LineageOS Camera saved a front H.264 recording
at 1920×1080 with 298 frames in 9.89 seconds (30.12 fps). It saved a front
4:3 JPEG at 2320×1740. Camera2 advertised and decoded a largest JPEG of
2320×1748. A recorder with a separate 640×480 preview delivered 1080p
at 30.12 fps and SD at 15.40 fps. All three recordings decoded in full.
A pair of 1080p preview and analysis streams delivered 439 images at
30.14 fps by image timestamps and 30.15 fps by elapsed delivery time.
These tests used the front sensor's built-in pattern.

Handset tests used a Camera2 preview surface and a YUV analysis reader together.
At 1920×1080, the reader received 60.03 fps on Power Saver. At 3840×2160,
it received 60.23 fps on Performance. In one uninterrupted 3840×2160 session,
switching the requested rate from 30 to 60 and back delivered 30.00, 60.08
and 30.01 fps, with increasing image timestamps throughout.

For Android input surfaces, the encoder selects its default AVC level for up
to 60 submitted frames per second. CameraX can configure 30 fps for rate
control while sending frames faster. A portrait UHD recording therefore
signals Level 5.2. Explicit caller levels, the target bitrate and the GOP
configuration keep their negotiated values.

When native hardware encoding and rear video modes are enabled, the port
registers the phone's Venus H.264 encoder with Android's media service on
qualified images. Camera2 apps can use a MediaRecorder input surface and a
separate preview. The provider assigns rear camera ID 0 and front ID 1 to
match Android's camcorder profiles. Apps can discover both through
`CameraCharacteristics.LENS_FACING`. Apps that saved an earlier camera ID
may need to select the lens again. Rear FHD and UHD camcorder profiles
default to 30 fps, and Camera2 clients can request 60 fps. Set
`mobile.oneplus8.waydroidCamera.hardwareEncoding = false;` to use the
image's original codecs.

With a live preview, an Android MediaRecorder test saved 1080p at 60.00 fps
and 4K at 59.97 fps. The 4K test used the Performance power profile.
Both MP4 files decoded in full. The image's software encoder previously
delivered 32.67 fps for the same 1080p60 request.

Phosh and the Android launcher both open the Camera supplied by LineageOS
(`org.lineageos.aperture`). Waydroid exports the desktop entry when Android
starts. On a pre-existing installation where it is hidden, set `NoDisplay=false`
in `~/.local/share/applications/waydroid.org.lineageos.aperture.desktop`.
An ordinary system image update supplies the next version of Camera.

The factory LineageOS 20 app uses a shared camera stream for portrait video.
With the hardware encoder enabled, the allocator uses coherent linear buffers
for CPU-readable RGB encoder surfaces on MSM. In the Performance profile,
stock Camera saved 474 frames at 2160×3840 in 8.59 seconds (55.2 fps) with
4K60 selected. The previous allocator delivered about 13.5 fps. The stock app
can crop the portrait 1080p recording. The separate [Aperture test build](aperture/README.md)
is for comparing CameraX stream selection. The normal installation uses the
factory app. Camera HAL and encoder overlays are qualified against specific
system and vendor image pairs. A new image pair needs independent testing.

On the tested LineageOS 20 image, SystemUI sometimes repeatedly toggles the
navigation-hint overlay during startup. This can relaunch the launcher and
camera activities before the first frame arrives. Reopening Camera after the
launcher settled restored capture in handset tests. See the
[System UI navigation hint test](../../../pkgs/waydroid-systemui/README.md)
for the startup comparison and candidate framework patch.

## Bounded Camera2 probe

`probe/CameraProbe.java` opens Camera2 for 15 seconds with a SurfaceView and YUV
analysis reader. It logs only frame counts and state/error names, never pixels.
The phone must be unlocked with Android awake and visible; an asleep display has
no preview surface and is not an acquisition failure. `analysis_only=true`
separates acquisition from compositor import, `height=960` tests the four-three
feed, `lens_facing=back/front` selects the lens, and `focus_probe=true` triggers one
central rear focus request and logs actual Android AF states. The APK has only
CAMERA permission and no account or network access.

For a video test, pass integer extras `width`, `height` and `fps`. The probe
checks the advertised YUV size, minimum frame duration and AE target range
before submitting the capture request. Run each enabled resolution at 30 and
60, then repeat with `analysis_only=false` for preview. The final log reports
frame count, image-timestamp FPS, wall-clock delivery FPS, longest image gap and
non-increasing timestamps. Compare both cadences with the requested rate.
Exercise an ordinary Android camera’s rear/front switching and verify that
closing the client releases the native camera.

Start `.StillProbe --es lens_facing front` to enumerate JPEG sizes, capture
the largest advertised size and decode it in memory. Its log reports the
decoded dimensions and compressed byte count. Add `--ei preview_width 1920
--ei preview_height 1080` to require a simultaneous YUV companion. For
the full-size rear JPEG use `--es lens_facing back --ez jpeg_only true`
to check that the largest JPEG size is exclusive to still capture.

No QR credentials or captured images belong in the evidence.

## MediaRecorder qualification

The same debug APK includes `.RecorderProbe`. Grant camera permission once,
keep Android awake and start an eight-second Camera2 recording with these commands.

```sh
adb shell am start -n org.mobilelinux.cameraprobe/.RecorderProbe \
  --es lens_facing back --ei width 1920 --ei height 1080 --ei fps 60 --ez check_profile true
adb logcat -s RecorderProbe:I
```

With `check_profile`, the activity verifies that Android exposes the matching
camcorder profile for the selected lens. It checks the surface encoder choice, records an AVC MP4
and reads its video track. It reports SPS profile and level, dimensions,
color tags, sample count, track duration, key frames, presentation timestamp
cadence, wall-clock cadence and the longest frame gap. Both cadence
measurements must reach 90% of the requested rate. Set the float extra
`min_fps` to select a different acceptance threshold. During recording,
`adb shell dumpsys media.resource_manager` identifies the allocated component.

Use `--ez preview false` for recorder-only Camera2, or `--ez synthetic true`
for timed EGL color bars drawn directly into MediaRecorder. Set
`--ez keep_clip true` to retain synthetic input under the app's private
cache. Camera2 retention also requires `--ez test_pattern true`, which
declares that an external sensor test pattern is already active. The activity
logs the relative path. Read it from a debug APK with
`adb exec-out run-as org.mobilelinux.cameraprobe cat cache/<name>.mp4`.

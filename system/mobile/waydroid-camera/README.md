# OnePlus 8 Android camera bridge

The shared OnePlus 8 module follows `mobile.androidApps.enable`, with an explicit
camera override available. Crystal has Android enabled; Chimera currently does
not. Enabling Android on another shared OnePlus configuration includes the same
camera implementation rather than requiring a host-specific camera setting.

## Image and device boundaries

The ARM32 external HAL is built from pinned public Android 13 sources and linked
against the qualified public image pair. It preserves the inherited 3.4 class
layouts used by the installed 3.5/3.6 libraries. Only the shared library and camera
XML enter the phone closure; Android sources, SDK and link libraries stay on
native ARM builders. Android images and application data remain unmodified.
Unqualified image changes disable only owned overlay files. Conflicting user or
writable-layer overrides are preserved and reported.

The exact-kernel loopback module must match its expected source identity. Its
private relays are video42 (`AndroidRearCamera`) and video43
(`AndroidFrontCamera`). Host nodes stay root:video 0660. Android receives separate
cameraserver:camera aliases; physical camera nodes are never exposed. A warm
upgrade from the previous single relay needs a controlled unload at reference
count zero before the two-device preparation. Preparation never silently
replaces an unrelated loaded module.

## Capture and focus ownership

Two event watchers sleep in poll while idle. The demand controller owns one
physical producer and awaits its complete release before selecting the other
sensor. Consumer close, watcher failure and service stop all release capture.
Neither watcher nor supervisor reads or saves image pixels.

The path is libcamera through the existing PipeWire camera node, full-field RGBA,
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
success. Crystal accepted upright front/rear switching and repeated Signal scanner opens.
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

## Bounded Camera2 probe

`probe/CameraProbe.java` opens Camera2 for 15 seconds with a SurfaceView and YUV
analysis reader. It logs only frame counts and state/error names, never pixels.
The phone must be unlocked with Android awake and visible; an asleep display has
no preview surface and is not an acquisition failure. `analysis_only=true`
separates acquisition from compositor import, `height=960` tests the four-three
feed, `camera_id=142/143` selects rear/front, and `focus_probe=true` triggers one
central rear focus request and logs actual Android AF states. The APK has only
CAMERA permission and no account or network access.

Evidence: `<artifact-directory>`.
No QR credentials or captured images belong in the evidence.

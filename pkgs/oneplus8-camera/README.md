# OnePlus 8 camera development

The first bring-up targeted the Truly IMX471 front module on `instantnoodle`,
using CCI1 bus 0 at Linux I2C address `0x10` and CSIPHY2. The current camera
profile also supports the IMX586 main rear sensor.

## Main rear camera frame rate

The IMX586 can capture its full 4000 × 3000 binned field at 30 or 60 fps.
The driver defaults to the lower sensor clock for photos and 30 fps video.
Request 60 fps before starting a stream to select the faster clock. Boards
that describe only the lower link frequency continue to expose up to 30 fps
at this size.

On a OnePlus 8, PipeWire delivered 3992 × 3000 NV12 at 30.01, 60.02, and
30.01 fps across three successive sessions of 150 frames each. These rates
measure the native camera source. Android recording also depends on the
streams selected by the app and camera provider.

For simultaneous 4:3 preview and UHD video, the native source also offers
3840 × 2880. On the GPU ISP its NV12 rows have a 3840-byte stride. A
consumer can extract a centered 3840 × 2160 frame from this view without
resizing it. Use 3992 × 3000 for the widest processed image.

## Auxiliary sensor identification

Two optional diagnostics read an auxiliary sensor ID once and release its
power votes. Each requires its board DT and matching kernel module. Enable
`mobile.oneplus8.camera.ultrawideProbe.enable` for the Ofilm IMX481 or
`mobile.oneplus8.camera.macroProbe.enable` for the Shine GC2375.
Both options default to off.

| Module | Board connection | Expected ID |
| --- | --- | --- |
| IMX481 ultrawide | CCI1 bus 1, address `0x1a`, MCLK3 at 19.2 MHz | `0x0481` at `0x0016` |
| GC2375 macro | CCI0 bus 1, address `0x17`, MCLK1 at 24 MHz | `0x2375` at `0xf0` |

The GC2375 stock module overrides the board's 19.2 MHz clock default during
power-up. Its single-lane RAW10 mode is 1600 × 1200. A successful diagnostic
logs the chip ID followed by power release. Both modules returned the expected
IDs on a development handset. Macro capture still requires a streaming driver.

### Native ultrawide capture

`mobile.oneplus8.camera.ultrawideStream.enable` selects the IMX481 streaming
driver and its CSIPHY3 endpoints. This option defaults to off and is mutually
exclusive with the ultrawide identification probe.

The single native mode uses 4656 × 3496 RGGB RAW10 on virtual channel 0,
four D-PHY lanes at 659.2 MHz and a frame rate of about 30.14 fps. The build
extracts the register sequence from the stock OnePlus 8 ODM file
`com.qti.sensormodule.ofilm_imx481.bin`. From a directory containing that
file, run `nix-store --add-fixed sha256 com.qti.sensormodule.ofilm_imx481.bin`.
Its SHA-256 is `06b0c2174b6724e54f3368709bea61dc81487766050ed64459a30d571779cac7`.
On a OnePlus 8, libcamera delivered 40 consecutive 4656 × 3496 packed
RAW10 frames at 30.14 fps. A second capture also delivered image data.
After each stop the sensor released its clock and regulator votes. The
Waydroid camera provider currently exposes the main and front cameras.

With the streaming driver enabled, the simple IPA uses the IMX481
analogue gain curve (1× through 16×) and the Ofilm module's RAW10 black
level of 64 on all four Bayer channels. It runs automatic white balance
and exposure. Ultrawide color matrices and lens shading require separate
calibration.

With `rearStream.enable` also set, GNOME Camera uses its three-camera
selection menu. A WirePlumber rule names the IMX481 source **Built-in
Ultrawide Camera** and keeps the existing main and front names so saved
selections still match. Camera requests the largest processed photo source
and scales it for the viewfinder.

On one OnePlus 8, the GPU software ISP delivered 16 consecutive
4648 × 3496 XRGB8888 frames from the ultrawide. Each PipeWire source
produced changing frames at its maximum processed size, 3992 × 3000 (main),
2320 × 1748 (front) and 4648 × 3496 (ultrawide). Switching from ultrawide
to main to front and back in GNOME Camera delivered fresh frames to its GTK
preview for every selection. Closing and reopening Camera restored the
ultrawide and resumed the preview. Field of view, orientation against a
reference target and optical color accuracy still need physical measurements.

## Initial front-camera bring-up

The driver comes from upstream Linux commit
`b272a1780e8515617fed2564edccb8da8431d707`, including the control-error fix after
the initial IMX471 addition. The local patch adds OF enumeration and the
separate analog, digital and I/O supplies. It retains the ACPI supply contract.
The proposed binding accompanies the patch. Sensor detection and initial
RAW10 capture are observed on the test handset; upstream review remains pending.

Stock evidence comes from the preserved OnePlus 8 Android B boot image,
19855 overlay and `com.qti.sensormodule.truly_imx471.bin` in the ODM image.
The stock sequence enables VANA, VDIG, VIO, the 19.2 MHz clock, then releases
reset, with 1 ms between steps. Shutdown reverses it. GPIO24 gates analog
power, GPIO90 is reset and GPIO96 supplies MCLK2. PM8009 L3 supplies 1.056 V
core power and L7 supplies 1.8 V I/O. The external analog regulator is modeled
as an enable gate fed by the existing BOB supply; its output voltage has not
been measured and is not invented here.

`dtb.py` layers this wiring over the selected DTB, including existing haptics
and slider changes. It verifies exact device compatibility, supply identity
and voltage, disabled camera controllers and unused sensor topology. It
rejects unrelated property changes and checks reciprocal media links.
Camera PHY/PLL supplies and CSI lane numbering follow the stock topology
and upstream SM8250 RB5 camera overlay.

The initial mode is upstream's 1928 by 1088 RAW10, four-lane, 200 MHz mode.
Its initialization table differs from the stock phone table. The test handset identified
the sensor and captured four complete, sequential frames through CSIPHY2,
CSID0 and VFE0 RDI0. Image quality, native phone modes, orientation, exposure
and camera-application integration remain unqualified.

The first requested color-bar capture produced a real scene. The upstream
test-pattern control writes only register 0x0600; the stock solid-color
sequence writes 0 to 0x0600 and 1 to 0x0601. The separate register-width patch
uses a 16-bit CCI write. Qualify the resulting pattern from frame content,
not just the cached V4L2 control value.

The initial CCI probe also missed its CAMCC power-domain provider after the
deferred-probe deadline. A targeted reprobe bound the sensor without rebooting.
Load CAMCC in stage 1 so the provider is present before stage-2 coldplug; this
boot-order correction still needs a fresh boot check. After initial capture,
the sensor, CCI and CAMSS all returned to runtime suspend.

Build the module against the exact running kernel with the persistent ccache
overlay on a native ARM builder. The baseline CCI helper is rebuilt only to
provide its real module exports to modpost; only IMX471 is installed. Do not
replace the phone's existing CCI or media core modules. The first DT change
requires a reboot, while subsequent leaf-driver iterations can use the same
kernel. Preserve Android B and handset calibration.

# Camera quality statistics

This development tool measures the OnePlus 8 rear PipeWire camera without
writing photos or exporting image pixels. It requests the enabled 3992 × 3000
BGRx mode, waits for 120 frames, then prints a 12 × 8 grid of RGB means,
clipped fractions and unclipped RGB means. The GStreamer plugin environment
must match the deployed camera stack.

Build `packages.aarch64-linux.oneplus8-camera-quality` natively. Pass the rear
camera's PipeWire object serial to `camera-quality-statistics`; obtain it from
`pw-dump` by matching a libcamera `Video/Source` with location `back`.
Close other camera clients first and use an outer timeout for unattended runs.
The tool releases its sample and stops its pipeline before exiting.

These are processed-pixel measurements, not raw sensor statistics or a color
calibration. Approximate white/red/green/blue objects can reveal clipping,
casts and consistency, but are not known colorimetric references. Do not fit
a color matrix to their assumed RGB values. Sensor exposure/gain metadata
and factory-calibration provenance must be collected separately.

## Flash timing qualification

`camera-flash-qualify PIPEWIRE_CAMERA_NODE V4L2_FLASH_SUBDEVICE` performs one
100 mA, 500 ms software strobe after 60 baseline frames, then observes frames
for 2.5 seconds. It prints only arrival times, source timestamps, frame numbers
and coarse RGB means. Close other camera clients and verify that the specified
flash belongs to the rear sensor before running it. Subdevice numbers are not
stable across boots; discover the flash entity by name and device-tree association.

Start with the Phosh torch off: opening the V4L2 interface suppresses sysfs torch
control. The tool acquires an advisory V4L2 lease, refuses a pre-existing V4L2
torch or external strobe, validates current and timeout against advertised ranges, and explicitly
stops the light before closing. It restores the previous intensity and timeout.
SIGINT and SIGTERM request cleanup; the programmed hardware timeout is intended
to bound illumination if the process fails. Qualifying this cutoff is part of the
test. An outer service deadline is still required.

On PM8150L the driver's `strobe_status` is cached and is not updated by the
hardware timeout. A successful tool exit proves explicit cleanup, not the optical
cutoff or correct exposure timing. Qualify those from the measured response and
a physical observation. This is a development test, not Camera's Off/On/Auto
implementation or a color-calibration fixture.

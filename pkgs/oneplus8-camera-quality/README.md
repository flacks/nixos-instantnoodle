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

These measurements describe processed pixels. Approximate white, red, green
and blue objects can reveal clipping, casts and consistency. They lack a
known colorimetric reference. Do not fit a color matrix to their assumed
RGB values. Establish factory calibration provenance separately.

## Exposure for the measured frame

Use the camera app's patched `pipewiresrc` plugin with the `camera-state`
property. The system plugin may lack it. Opt in with a positive rear camera
object serial. The grid on stdout stays compatible with `flat_field.py`.

```sh
camera-quality-statistics --exposure "$serial" >grid.json 2>exposure.log
```

On success, the tool writes one line such as
`{"exposure_us":20000,"analogue_gain":2.5}` to stderr. Library diagnostics
can also appear on stderr. The report contains only the measured exposure
in microseconds and the linear analogue gain factor. No camera controls
are written. The report does not establish fixed white balance or focus.

The source publishes completed request metadata asynchronously. The tool
checks the target serial, active stream, validity and exact frame sequence
against the measured buffer. Missing support, skipped results and invalid
values fail the opt-in run without printing a grid. Check the exit status
before comparing captures. If the white target clips, try evenly lit matte
gray and repeat the measurement under the same conditions.

## Fixed exposure for a bright target

When the automatic exposure clips a flat target, close all camera clients
and confirm that the rear source is idle. Use this option only in an
exclusive temporary test stream with the patched plugin. Keep the light,
target and phone fixed across both readings.

```sh
timeout -k 6s 25s camera-quality-statistics --fixed-field "$serial" >grid.json 2>exposure.log
```

This mode requests manual exposure at 16,667 µs and 5× analogue gain.
It requires a matching camera, stream, request cookie and frame, and
accepts at most 50 µs and 0.1× deviation for sensor quantization. Check
the actual reported numbers on both runs. Automatic white balance and
focus may still vary. This preset can be too dark for other scenes.

Before printing a grid, the tool requests automatic exposure again and
requires a new matching result with exposure or gain outside the manual
range. This conservative check can reject an automatic result close to the
preset. SIGINT and SIGTERM request cleanup. A kill or stream failure can
prevent confirmation. Check that the camera returns to idle after each
run. Neither ordinary mode nor `--exposure` submits any controls.

## Offline flat-field comparison

Use two independent JSON outputs of `camera-quality-statistics` from the same
rear module, full field and orientation. Fill the frame with a uniformly lit
matte neutral target. Keep the light, geometry, focus and exposure fixed.
Check actual exposure time, gain and white balance separately. Repeat each
measurement to estimate drift before comparing changes.

```sh
python3 flat_field.py --matched-setup reference.json candidate.json
python3 -B test_flat_field.py
```

The flag confirms those conditions. The files cannot establish them. Each
file must contain the complete 3992 × 3000 grid with the expected stride
sample counts, zero clipped samples and RGB means from 32 to 249 in every
tile. Each center channel's higher mean must be at most 1.10 times the lower
one. These screening limits help catch poor exposure and setup changes.

For each processed RGB channel, the report gives the central 2 × 2 mean and
each 2 × 2 corner as a percentage of that mean. Signed side differences use
the outer two columns or rows in the same units. Each tile has equal weight.
`delta_pp` is candidate minus reference in percentage points. Nonuniform light,
automatic controls and tone mapping can all affect these results. They cannot
establish absolute lens correction or stock equivalence. The command never
opens a camera, changes tuning or writes images.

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

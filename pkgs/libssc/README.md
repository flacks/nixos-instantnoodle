# OnePlus 8 SSC compatibility

The phone's pinned libssc 0.2.2 requests `ambient_light`. Chimera's stock
STK33502 firmware instead publishes `wise_light`, with the standard
`sns_ambient_light.proto` measurements. Prefer the standard sensor and fall
back once only when discovery returns no sensor. Transport errors and
cancellation remain errors.

The preceding lifecycle patch makes report handlers and pending requests own
separate references to their operation context. Terminal completion disconnects
report handling once; late send callbacks cannot finish the task again. This
also covers enable operations because they share the report handler.

The synchronous sensor wrappers also start their receiver only after releasing
its GLib context. A shared, per-open handshake waits for the receiver loop to
dispatch; it does not wait for an on-change sensor to report a measurement.
Shutdown joins the receiver before releasing its loop and clears the handles
for later reopens. Open/close errors retain their `GError`, and failed opens
leave no measurement handler or receiver thread behind. This fixes the
accelerometer claim deadlock observed in iio-sensor-proxy after a normal boot.

Build the native ARM package with `hydraJobs.chimera-libssc`. These patches are
based on the phone's pinned library source. This package alone does not change
either phone's services, firmware or calibration. Persistent initialization and
desktop integration are tracked in the OnePlus 8 XWiki sensor page.

# OnePlus 8 SSC compatibility

Upstream libssc 0.4.4 requests `ambient_light`. Chimera's stock
STK33502 firmware instead publishes `wise_light`, with the standard
`sns_ambient_light.proto` measurements. Prefer the standard sensor and fall
back once only when discovery returns no sensor. Transport errors and
cancellation remain errors.

The discovery lifecycle patch makes report handlers and pending requests own
separate references to their operation context. Terminal completion disconnects
report handling once; late send callbacks cannot finish the task again. This
also covers enable operations because they share the report handler.

The synchronous wrappers dispatch task completion in the caller's GLib context.
They preserve open and close errors and clear measurement handlers after a failed
open so a retry can subscribe cleanly.

Build the native ARM package with `phoneJobs.chimera-libssc`. To exercise the
fallback on Chimera, run `ssccli --sensor light --timeout 1` and check for a lux
measurement. Persistent initialization and desktop integration are tracked in
the OnePlus 8 XWiki sensor page.

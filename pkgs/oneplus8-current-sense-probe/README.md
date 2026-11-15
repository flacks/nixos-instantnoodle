# PM8150B current-channel coupling diagnostic

Author: Jean Lucas <jean@4ray.co>

This optional development module tests whether BATIF register `0x1282`, bit 6,
affects the internal battery-current measurements on the OnePlus 8. It does not
establish that this channel supplies charge termination, and is not a charging
fix. It is absent from production services, profiles and boot images.

Build with the exact deployed kernel argument on a native ARM builder. The
package requires its persistent ccache compiler, identical configuration and
actual full-build `Module.symvers`; it does not rebuild the base kernel or use
private driver layouts.

The module refuses loading unless explicitly passed `arm=1`. A separately
approved host actor must verify the target/kernel/module identities, inhibit
sleep and prove that the phone is physically unplugged. Loading then runs one
synchronous transaction: five seconds unchanged, fifteen seconds with only the
IBATT channel bit enabled, verified masked restoration, and five seconds
unchanged. A thirty-second boottime deadline bounds the observation phases;
inverse cleanup is still attempted after a deadline. There is no worker, IRQ
handler, charger-driver replacement or lasting sampling loop.

The transaction requires USB absent, main charging disabled and charger state 7
before admission and throughout the observation. It requires the initial ADC
configuration `0xbf` and preserves every other bit. Only the single ADC bit is
writable: current, voltage, temperature, termination, watchdog, threshold, radio,
GPIO, firmware, boot and profile settings are outside this module's write API.

Every possibly partial forward write is treated as owned. Cleanup permits at
most two inverse attempts and verifies readback even after a transport error.
An unverified inverse leaves the diagnostic loaded and self-pinned, with
`restoration_pending=1` and retained device/driver references. Keep USB unplugged,
stop the test and arrange separately authorized recovery; do not force unload or
report a zero `insmod` exit as success. This explicit failure state is not normal
completion. After verified cleanup, initialization releases all borrowed
references and a normal unload performs no register writes.

Pair kernel phase markers with external BQ current/voltage, raw IADC, converted
FG current and shadow copies. A repeatable current response establishes coupling
only. No response ends this bit experiment; further bits or a charging experiment
require new evidence and review.

Run `python3 test.py` for the actual transaction core's injected-I/O tests. Native
Kbuild also runs these cases and checks warnings, MODPOST and configuration
identity. Those tests do not qualify physical behavior. Loading needs an exact
reviewed physical packet and approval.

# Cellular intent during modem recovery

This Phosh variant is selected only for OnePlus 8 operational modem recovery.
The board has a declared cellular controller even when no current ModemManager
object exists. Its existing NetworkManager client supplies availability and the
requested Cellular state, so the ordinary button remains usable during cold
intentional-Off startup and recovery. A second press can cancel On before the
modem appears. Registration, SIM, signal and actual network readiness still come
from ModemManager. No additional client, polling, APN changes or recovery owner
is added.

The test compiles the actual getters, notification callback and click handler
with synthetic NM/UI peers. It covers absent MM, repeated toggles, external Off
and NM bus loss. The source wiring checks and native Phosh build supplement this
boundary test; they do not establish physical UI acceptance.

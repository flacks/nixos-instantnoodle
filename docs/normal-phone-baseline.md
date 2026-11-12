# Normal phone profiles

The normal voice profile composes camera/fingerprint support, the voice kernel,
the existing power option hooks, retained-controller support, then operational
modem recovery. `mkOnePlus8OperationalModem` selects the generation-owned modem
coordinator; it is part of `mkPhone`. Consumers constructing their own voice
profiles must apply that wrapper explicitly.

Kernel mode, initrd client ordering, inherited Sahara transport and generation
ownership must move together. The pre-switch check rejects incompatible live
mode changes. Preserve its reboot requirement when moving between legacy and
operational profiles. Changing apps does not authorize changing modem ownership.

The shared Phosh module owns the Cellular-intent package overlay once. Operational
modem configuration asserts the capability but does not apply a second overlay.

`mkOnePlus8WifiSuspend` is a separate, optional final kernel layer for the seven
normal-binding Wi-Fi suspend patches. Apply it after the operational voice
profile. It preserves inherited configuration checks and runs the extracted-C
fixtures during native kernel preparation. It does not enable automatic suspend
or claim physical rail removal, manual-unbind safety, or universal device
qualification. A consumer should enable it only for a qualified handset; the
reference deployment currently enables it on one of its two phones.

Both profiles retain the daily-apps option, including Contacts, Calendar, Geary,
Calculator, GNOME Online Accounts and Evolution Data Server. Accounts and contact
data remain user state. When promoting an update, compare the actual normal
outputs against their running kernel recipes and service graph; checking a
diagnostic output with extra enablement does not establish the normal default.

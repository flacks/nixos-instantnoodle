# UTC listener

`--utc` adds listener 11 with the stock 20 KiB shared buffer. It services only
request `0x302`: a 16-byte response containing a reserved zero word, whole UTC
seconds, zero nanoseconds and signed status. The provider uses CLOCK_REALTIME;
this is ordinary wall-clock metadata, not authenticated time. Unknown requests
fail without writing a response. Clock errors and values outside 2020 through
UINT32_MAX minus one return failure status with zero time. The upper bound also
avoids overflow when the installed firmware adds one second.

The installed Keymaster unconditionally calls `time_getutcsec` while adding
origin tags during key generation. Without this listener, Crystal's ephemeral
fingerprint-authenticated HMAC key request returned -49 before Begin. This
matches the earlier disposable AES experiment on Chimera. Supplying a creation
date tag does not replace that unconditional firmware call.

The service uses the existing checked TEE callback transport and shares its
provider context with the filesystem and optional RPMB services. Startup must
register every selected listener before readiness. UTC mode uses one transport
attempt; uncertain failures are not retried. It performs no clock setting,
Keymaster configuration, credential enrollment or boot-policy change.

The ABI was extracted from the preserved OnePlus 8 `libdrmtime.so`, SHA-256
`95be2a5a8fceaa4e9fb64c5732f44ad39ed7a5c43ff83cf1c2818ab8d16ce686`, and tested
by the earlier `qseecom-utc-probe`. Static evidence is recorded in
`chimera-keymaster-time-static.json` and `oneplus8-keymaster-auth-generate.decomp.c`
in the project artifacts. `test-utc.c` exercises the actual handler, unaligned
input, response bounds, invalid clocks and unknown commands. The main-program
tests cover optional registration with and without RPMB and one-attempt cleanup.

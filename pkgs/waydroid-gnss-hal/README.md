# NMEA parser foundation for a Waydroid GNSS HAL

`nmea.h` contains the host-tested NMEA helpers intended for an Android 13 AIDL
GNSS V2 vendor HAL: checksum validation, field splitting, coordinate
conversion and UTC-to-epoch conversion. `nmea-test.cpp` exercises those
helpers with valid sentences, malformed fields, both hemispheres and invalid
timestamps. Both the GNSS API and its generated headers were confirmed from
the pinned Android 13 sources; AIDL code generation succeeded with the pinned
Android 13 `aidl` tool.

No Android HAL binary is built yet. The Waydroid image has the GNSS V2
interface library but no GNSS service, and a real HAL needs:

- AIDL-generated GNSS V2 sources. The pinned Android 13 `aidl` tool is an
  x86_64 host binary, so code generation must run on an x86_64 builder and its
  output passed to the ARM build, or an AIDL compiler must be built for ARM.
- Android bionic and binder headers plus Waydroid's `libbinder_ndk.so`,
  `liblog.so`, `libbase.so` and `libc++.so` on a native aarch64 build host.
  nixpkgs' NDK package refuses aarch64 build hosts.
- The host socket bridge (`system/mobile/waydroid-location.py`) bound into the
  container, an init service, and a VINTF manifest entry.

Until that build path is settled, no unverified HAL source is retained. A
real Waydroid boot must verify the GNSS provider, the fused provider and an
application fix before this can be called integrated.

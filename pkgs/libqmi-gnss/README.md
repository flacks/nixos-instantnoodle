# Qualcomm location application clients

This package backports upstream [client registration support](https://gitlab.freedesktop.org/mobile-broadband/libqmi/-/commit/532de37e84dac82936b056e28fb71ce4c7af60d6)
to libqmi 1.38.0 and adds the documented 64-bit engine lock mask fields. It also lets `qmicli
--loc-get-engine-lock` decode firmware that returns only the newer mask.

On Chimera's OnePlus 8 / SDX55, the original engine mask is 3 (AFW and NFW
blocked). Permitting AFW while retaining the NFW block, then registering AFW
before LOC Start, produces satellite, position-status and NMEA indications.
Changing the engine lock alone does not make the existing ModemManager start
sequence work: its omitted client type defaults to NFW, and it registers events
only after Start.

This library alone does not enable GPS, change location restrictions or alter
the installed system. The [development ModemManager package](../modemmanager-gnss/README.md)
now implements on-demand sessions and has delivered genuine satellite fixes
through both its direct API and a bounded GeoClue backend trial. Fresh-connection
policy recovery, Phosh consent and persistent deployment remain unfinished;
the shared GNSS option stays disabled on both phones.

Protocol authority is Qualcomm's location implementation published by Sony at
revision `2adc5171415a6f7dbdd197286fee1beea08119f0`:

- [Message definitions](https://github.com/sonyxperiadev/vendor-qcom-opensource-location/blob/2adc5171415a6f7dbdd197286fee1beea08119f0/loc_api/loc_api_v02/location_service_v02.h)
- [Wire layout](https://github.com/sonyxperiadev/vendor-qcom-opensource-location/blob/2adc5171415a6f7dbdd197286fee1beea08119f0/loc_api/loc_api_v02/location_service_v02.c)
- [AFW registration](https://github.com/sonyxperiadev/vendor-qcom-opensource-location/blob/2adc5171415a6f7dbdd197286fee1beea08119f0/loc_api/loc_api_v02/loc_api_v02_client.cpp#L1254)

The patch adds generated request serialization tests, an indication fixture from
the modem, legacy-response coverage and preservation of an unknown bit above
bit 31. Public mask accessors deliberately use `guint64`: an enum containing only
the currently defined low bits would truncate unknown higher bits. Set Engine
Lock still requires a legacy Lock Type; the optional mask takes precedence on
firmware that supports it.

The registration backport retains upstream `Since: 1.40` annotations. The lock
mask extension uses local `Since: 1.38` annotations, not an upstream release
promise; adjust those before submitting the remaining delta.
The project record and remaining acceptance are in [XWiki](https://wiki.tailnet.4ray.co/wiki/research/view/Devices/OnePlus8/GNSS/).

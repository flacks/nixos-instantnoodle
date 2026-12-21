# SDX55 outgoing ringback source

Build this diagnostic separately from the phone system with the OnePlus 8
package set. It has no service, installer or changes to the voice path.

Run `oneplus8-ringback-status 120` on the test handset. The time argument
accepts 30 to 120 seconds. Confirm that the SDX55 advertises the VOICE
service on QRTR node 3. Wait for `ready`, then place one ordinary outgoing
cellular call, allow the other phone to ring and answer. End the call and
check for `released` and successful exit. A private VOICE client subscribes
to call indications for the observation window and releases its own client ID.
The reader does not dial, answer, write settings or open any audio stream.

The output gives the state of one outgoing leg and, while alerting, the
source requested by the modem. It discards identifiers and does not decode
remote-party information. Keep library debug and trace logging disabled.
The reader checks the two arrays on the same indication and uses the alert
only when its call ID matches. A second outgoing call is eligible
when the other call is held. The alert list can be in either order and can
omit the held call. A report about only the held call leaves the source
unknown for the ringing call. Other overlapping calls are ignored.
An absent, unknown or malformed alert field cannot authorize tone playback.

| Observation | Interpretation |
| --- | --- |
| `ringing source=phone` | The modem requested local ringback. |
| `ringing source=network` | Check receive audio before answer. A generated tone could mask a network announcement. |
| Missing or ambiguous source | The indication does not establish who supplies ringback. |
| No alerting indication observed | Inconclusive. Check the subscription and the modem call state separately. |

The deployed libqmi 1.38 handles call state. The optional alerting type
uses the [All Call Status layout](https://github.com/linux-mobile-broadband/libqmi/blob/main/data/qmi-service-voice.json)
and [QmiVoiceAlertingType mapping](https://github.com/linux-mobile-broadband/libqmi/blob/main/src/libqmi-glib/qmi-enums-voice.h)
documented for 1.40. A reported source does not by itself prove audio played.

# GVC audio-server reconnection

The test handset's volume buttons stopped responding after PipeWire was stopped
long enough for a GVC reconnect attempt to fail immediately. Settings
Daemon stayed alive, but no longer appeared as a PulseAudio client after
the server returned. Restarting only the MediaKeys target restored the
buttons, confirmed on the handset.

`idle_reconnect()` left its old source ID set while calling
`pa_context_connect()`. If that call synchronously emits
`PA_CONTEXT_FAILED`, the state callback sees a retry already scheduled and
does not create another. Clearing the ID afterward strands the client.
The patch clears the expiring ID before opening the replacement context.

Apply the same fix to the separately bundled GVC copies in GNOME Settings
Daemon and Phosh. The shared phone configuration owns both selections;
there is no polling service or desktop restart workaround.

`test.py` compiles the actual retry and state callbacks against a small
PulseAudio boundary fixture. The unpatched callback loses the first
synchronous retry. The patch survives repeated synchronous failures,
preserves asynchronous retries, avoids duplicate scheduling and reaches
READY when the server returns. Address and undefined-behavior sanitizers
are enabled. Physical startup, media playback and telephony volume still
require their respective live checks.

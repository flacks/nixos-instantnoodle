# Qualcomm GNSS session integration

This development package registers the qcom-soc LOC client as AFW before
requesting a GPS session. Other plugins retain the existing sequence. It uses
`libqmi-gnss` for client identification and the full 64-bit engine lock mask.
The shared OnePlus 8 configuration can select this package with
`mobile.oneplus8.gnss.enable`. That option remains disabled on both phones until
fresh-connection recovery and desktop permission handling are qualified.

A failed registration unregisters events. A Start transport failure first
attempts Stop, because the engine may have accepted the request even if its
response was lost. A failed Stop retains the client; a later start must clean
up that session before acquiring permission and starting again.

Location.Setup requests take the existing modem operation lock for their entire
asynchronous lifetime. Authorization and error paths release that lock.

The test handset's initial API trial rejected GPS startup at permission readback. A raw
comparison confirmed that the modern mask write was acknowledged while a later
query still reported AFW blocked; the equivalent legacy write changed the mask
from 3 to 2. The transaction helper therefore uses the legacy encoding when it
can represent the entire mask (AFW and NFW only). Masks containing any additional
bits retain the modern encoding. Both paths require full modern-mask queries and
verified readback; the compatibility choice does not discard unknown bits.

The application session changes only AFW permission. It requires a complete
modern lock mask, persists restoration ownership before writing, and reads the
mask back before Start. A private per-device journal binds ownership to the
host machine ID and stable QMI equipment identity through a digest; it does not
store either identifier directly. File and directory synchronization must finish
before permission is unlocked. A per-device process lock and operation nonce
prevent cooperating daemons or stale callbacks from replacing another lease.
Stop and failed startup restore an owned AFW bit against a fresh mask, preserving
other clients' restrictions and unknown high bits.
Restoration also runs when Stop fails, and ownership clears only after readback
or a fresh query confirms that the bit was already restored. An initially open
AFW bit is not owned and is not changed on release.

A replacement modem object loads any pending lease during location capability
initialization and restores the owned permission without requesting a GPS
session. That reconciliation participates in the operation teardown barrier,
so removal cannot start a concurrent policy query or close ports beneath it.
The lease survives object disposal and process death; it is retired only after
a fresh modern-mask query confirms AFW locked. The opt-in NixOS module supplies
`/var/lib/ModemManager/gnss` with mode 0700. Direct package users must supply that
private directory with trusted parents themselves.

LOC lock commands have an acknowledgement and an uncorrelated indication. The
transaction helper subscribes before sending, handles either order, and bounds
missing replies. Legacy masks remain readable, but cannot authorize application
policy writes: libqmi's optional-field parser conflates an absent modern field
with some malformed fields. A failed policy query fences its client, preventing
a late indication from being mistaken for a fresh read. Owned cleanup can make
one bounded retry through an additional LOC client. On QRTR, libqmi gives that
client another socket and client ID while retaining the original connection.
The QMI port tracks it for ordinary teardown. A successful recovery keeps using
the new policy client for later sessions; lease retirement never returns to the
uncertain client. Allocation or retry failure retains pending ownership and
requires a replacement modem object or after-exit recovery. Acquisition errors
remain errors even when their cleanup succeeds; recovery does not start GPS.

The opt-in service also runs a bounded `mm-gnss-restore` after the daemon exits.
It uses a direct QRTR connection and the same restore-only routine as the daemon.
No pending journal means no modem request. Otherwise it requires one unambiguous
QRTR node advertising DMS and LOC, selects equipment identity exactly as the QMI
modem backend does, and acquires that device's journal lock before allocating a
LOC client. Missing identity, an unavailable device, a live owner, ambiguous
nodes or failed readback retain pending intent and report failure. It never
starts GPS, unlocks AFW, resets the modem or attaches to the shared QMI proxy.
Own clients are released and its connection closed; a 60-second process deadline
bounds transport failure. The service allows 75 seconds for a stop command.

Systemd can begin ExecStopPost before killing remaining cgroup processes.
Additionally, qmi-proxy can retain an exited application's clients and requests
while another user holds the shared device open. The reconciler therefore proves
only observed AFW permission restoration. It does not prove that the old GPS
session stopped or that no previously submitted policy write can complete later.
The durable journal coordinates cooperating owners, not arbitrary policy writers.
Those transport and engine-lifecycle limits need hardware evidence before
production acceptance; closing the lease alone is not a release barrier.

The qcom-soc teardown hook fences new location requests and waits for current
ones before Stop, unregistration and policy restoration. Base-modem port closure
awaits this hook and propagates cleanup errors. Concurrent teardown callers share
one completion, and confirmed engine Stop stays reflected in the public location
state even if later cleanup fails. This covers ordinary asynchronous removal;
it cannot guarantee restoration after physical transport loss, SIGKILL,
or the daemon's forced shutdown deadline. A successful protocol transaction is
also not an atomic compare-and-swap against independent external policy writers.

The test handset's active-GPS service-stop test exposed a separate lifecycle issue:
systemd's default group-wide stop killed `qmi-proxy` before the daemon could
restore policy. The shared OnePlus 8 service uses `KillMode=mixed` so the proxy
survives the initial signal. A bounded hardware test then observed mask 3 after
the daemon stopped, before the independent cleanup guard could repair it.

The regression harnesses compile the actual callbacks against controlled
asynchronous firmware boundaries. They cover registration order, transport and
protocol errors, task ownership, concurrent Setup calls, indication/response
ordering, lock-mask preservation, readback failure and teardown ordering. Native
builds run these checks and ModemManager's existing suites. These are host tests,
separate from the hardware observations recorded below.

Assistance transfers subscribe to completion indications before sending each
part and advance only after both the response and indication succeed. A watchdog
bounds either missing message, and a late response releases its own task reference
without reviving a completed transfer. If an indication includes a part number,
it must match the part in flight; an absent optional number remains supported.
The predicted-orbits to XTRA fallback
retires the old watches before restarting. Host tests reproduce the old lost
indication race; the observed hardware timeout alone does not prove that race
occurred on the test handset.

An assisted open-window observation on the test handset now delivers genuine positions
through the standard GPS RAW/NMEA API, with advancing GPS timestamps and valid
GGA fixes. The first fix arrived about 14 seconds after that trial started;
previous sessions and cached assistance make this a reacquisition observation,
not a cold-start benchmark.

A bounded GeoClue 2.7.2 trial also delivered three fresh GPS GGA positions through
its standard application API, with network positioning disabled and the daemon
in a private network namespace. A denied diagnostic app did not start GPS. Two
allowed clients shared the engine: releasing the first kept it running, and
releasing the last stopped it and restored the full lock mask to 3. This used
root diagnostic clients, so Phosh's interactive permission flow is still
unqualified. GeoClue's reported 0–1 metre accuracy is its rough HDOP lookup, not
measured position error.

GeoClue's final release cleared the previously enabled 3GPP/CDMA sources and
left assisted mode enabled in the public source mask. The independent guard
restored the full source mask, refresh rate, signal setting, operation mode,
firmware lock mask, original daemon and D-Bus policy. Both cellular IP families
worked afterward. Persistent deployment remains unqualified.

The opt-in shared module supplies the standard NixOS GeoClue service, D-Bus
policy and service user. It selects Phosh's existing location agent, removes
automatic application exceptions, and isolates GeoClue from network-derived
positioning. It does not turn on the user's location setting or pre-authorize
apps. A scoped GeoClue patch also asks the agent for native applications:
upstream 2.7.2 skips that step for clients without a trusted XDG identity,
even without application exceptions. Native desktop IDs remain self-reported;
the prompt provides user consent, not sandbox isolation. Phosh 0.54 does not
remember these decisions. To evaluate without building a kernel, set `OPERATOR_FLAKE` to the consuming
flake reference, `PHONE_CONFIG` and `SECOND_PHONE_CONFIG` to its two full phone
configuration names, and `LEGACY_CONFIG` to its legacy diagnostic configuration.

```sh
python3 system/mobile/oneplus8/tests/gnss-config-eval.py \
  --flake "$OPERATOR_FLAKE" --legacy "$LEGACY_CONFIG" "$PHONE_CONFIG" "$SECOND_PHONE_CONFIG"
```

The consent calls have explicit human-response deadlines: five minutes for the
agent and 310 seconds for libgeoclue's outer Start, allowing the agent startup
grace. Each proxy's previous default is restored immediately after submitting
that call. Other methods keep their usual timeout. A diagnostic application's
own lifetime must also allow time for both consent and a location fix.
Applications linked to another libgeoclue build, or using D-Bus directly, keep
their own client deadlines. These changes do not add remote prompt cancellation.

## Production work still required

- Qualify the durable lease and initialization reconciliation on hardware.
  Host tests cover filesystem failures, process death, stale nonces and actual
  initialization/teardown callbacks. They do not prove recovery after a physical
  power cut or modem transport loss.
- Qualify the bounded fresh-client retry on hardware. Host tests cover failed
  allocation, failed recovery, late original replies, subsequent sessions and
  shutdown while allocation is pending. No whole-modem reset is used.
- The bounded after-exit trial passed on the test handset: a direct SIGKILL of the
  owning daemon was followed by successful ExecStopPost reconciliation, lock
  mask 3, no pending lease, an empty service cgroup and an independent engine
  OFF indication, before the fallback guard ran. Normal release also passed;
  the helper refused to modify a live owner's lease. This qualifies those
  traces, not all outstanding shared-proxy request orderings or transport loss.
  Continue using an independent guard for bounded device trials.
- Account for ModemManager's five-second sleep deadline and twenty-second daemon
  exit deadline. The awaited port barrier does not itself prevent physical sleep
  or forced exit while cleanup is pending. Do not claim suspend qualification from
  these host tests.
- Qualify Phosh's interactive location permissions and application failure
  recovery on the test handset before persistent deployment. The bounded GeoClue backend
  check covers satellite-only delivery, explicit denial and last-client release;
  it does not cover desktop consent or loss of the client/service transport.

## Per-call VoLTE hold and conference checks

The SDX55 build provides the optional CanSetHeld property and SetHeld method
on the ModemManager call object. VOICE All Call Status must identify one
ordinary IP voice conversation, active or held. Terminated entries in the
same report are ignored. A surviving single leg clears stale conference
membership when the modem confirms it is independent.

SetHeld uses the voice authorization check and revalidates the call identity
and state after authorization. The downstream libqmi Manage IP Calls request
addresses the call ID. A successful reply leaves the state transition to
the modem. Keep HoldAndAccept for intentional waiting-call and swap requests.

Conference operations use JoinMultiparty and LeaveMultiparty. Only the
expected pair may be present after authorization. A late completion must
never reactivate an ended leg. A rejected participant hangup leaves the
call visible. See the package's modemmanager-voice-hold.py checks for the
request encoding and the single-call and participant guards.

The installed system bus policy must pass SetHeld to the modem service
for its Voice authorization check. The package checks the installed XML.
From the repository root, run the following integration check as an
ordinary user with D-Bus tools available. It starts a private session bus
and an echo service. It accepts the output of a cross-architecture build.

```sh
system/mobile/tests/modemmanager-voice-bus.sh /path/to/modemmanager-output
```

The test sends both SetHeld values and the three participant methods.
An unlisted method must still be denied. Test a real call separately to
verify the modem response, Hold and Resume labels and two-way speech.

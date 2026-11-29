# Direct QRTR announcement diagnostic

An external modem can query the local service locator but cannot discover
the ADSP notifier through mainline QRTR's local-only server announcements.
This optional module lets a privileged userspace relay advertise its own
socket directly to one remote router, without publishing a duplicate
notifier instance to local PDR/APR clients.

The patch accepts only exact-size NEW_SERVER and DEL_SERVER packets whose
node and port match the sender. It preserves local registration and
broadcast behavior. It does not implement general inter-endpoint routing,
manufacture service states, or bypass the modem's readiness check.

Pass the exact booted `kernel` and a `kernelDevkit` directory containing
`baseline-kernel`, `.config` and the actual full-build `Module.symvers`.
Build natively on ARM with persistent ccache. The package checks the kernel
and configuration identities and builds only the QRTR module. Do not
live-replace this shared core: install the module in the matching initrd
and reboot through the retained-generation boot installer.

`test.py PATH` compiles the actual packet-validation function from the
realized package with host sanitizers and checks permission, framing,
command and ownership failures. Runtime qualification additionally uses a
temporary QRTR TUN endpoint to verify wire types, source/destination
addresses, rejection without CAP_NET_ADMIN, and absence from the local
service table.

On the test handset on October 4, 2026, an isolated relay of notifier instance 74
caused modem node 3 to subscribe to `msm/adsp/audio_pd/avs/audio` and receive
the real ADSP UP response. Two outgoing native VoLTE calls then reached
conversation and remained active until the bounded caller hung up. The
former readiness error token was absent in the first call's modem trace.
The owner heard no speech in either direction. Media transport and
production lifecycle integration remain unresolved.

This standalone module package is not enabled by any normal phone configuration.
The optional OnePlus 8 voice-trial kernel now incorporates these same patches
through `pkgs/oneplus8-voice-kernel`, avoiding live replacement of this shared
core. A separately qualified continuous runtime subsequently passed two-way
speech and desktop controls on the test handset. Automatic cold-boot activation and
processor-restart recovery remain follow-up work.

## Optional service-addressed data diagnostic

`namedData = true` additionally enables a scoped receive experiment. On the
external SDX55, the audio client sends its initial 100-byte greeting as a
wire-version-3, type-8 packet addressed to service 4101 / encoded instance 2.
Mainline labels type 8 as EXIT and rejects this non-control destination.
Header-only tracing measured that rejection; firmware inspection identifies
the greeting marker as `0x12345678`.

The experiment delivers such unconfirmed packets only to a unique socket
that used the privileged direct-announcement path for the matching name
and ingress endpoint. It preserves the payload and source address. A
withdrawal, close or failed announcement removes eligibility. Wrong names,
instances, endpoints, confirmation flags and ambiguous listeners are
rejected. Ordinary routing remains unchanged. Rejection diagnostics use
dynamic debug and contain header metadata only; they are off by default.

Run `test-named.py PACKAGE` against the realized package to exercise the
actual receive, registration and lookup functions with host sanitizers.
The fixture checks packet framing, source/payload preservation, rejection,
withdrawal, ambiguity, queue failure and balanced socket references. Its
mocked RCU/locking primitives do not establish concurrent lifecycle safety.
On-device qualification with a synthetic QRTR TUN endpoint passed, and the
real modem greeting reached a bounded userspace relay.

This is not a general multicast implementation or a production forwarding
solution. Endpoint reset/reuse and reannouncement remain unqualified. The
greeting is not an ordinary APR frame; subsequent observed modem commands
use extended version-1 APR headers. The diagnostic relay must preserve both
forms. Closing it during an active call can provoke a modem command timeout
and failed recovery. The continuous runtime adds endpoint/reset monitoring,
closes voice sessions before withdrawing transport, and stops visibly on
failure; this is still not general processor-restart recovery. Do not claim
call audio from the successful greeting alone.

Reference: [Qualcomm's cross-network QRTR forwarding change](https://android.googlesource.com/kernel/msm/+/e5f6a6769ceb8a30d1680303994be85edb7c2dd5).

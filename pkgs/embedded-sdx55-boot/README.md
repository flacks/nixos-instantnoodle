# Embedded SDX55 boot and recovery primitives

The boot/debug-recovery entry retains its normal behavior. Systems that
enable the operational modem start one coordinator for the lifetime of the
boot. It tracks firmware, service ownership and cellular capabilities separately.

`kernel_control.py` decodes version-1 status into immutable runtime/unavailable
states. Captured output from the actual C encoder is included in the boundary
tests. It retains one event descriptor, uses priority/error polling and seek/read,
and exposes only typed generation-named start/recover commands. Each command is
one unbuffered write. Errors and short replies require kernel reconciliation,
with no retry hidden in the adapter. The coordinator must journal admission and
run blocking actions in its bounded child.

`firmware.py` reuses the ordinary signed-image manifest loader. A joined worker
validates the exact board, booted kernel, original PCI/controller and consumed
current startup. It pins the fresh FIREHOSE port directory, checks the opened
character descriptor's device number, then rechecks port and generation before
exec. It passes that exact descriptor and the ownership lock to the existing
loader through `--transport-fd`; device names are never reopened by the loader.
The caller needs a loader with the inherited-transport capability.

The parent bounds and joins one worker through the existing command supervisor.
A debug/error result, timeout or unjoined child never causes an implicit reset
or retry. Existing current-generation Mission skips another image transfer.
Success requires actual current kernel Mission and its EFS/IP children. The
returned receipt describes that observation; runtime module acknowledgments,
mailbox/voice qualification and DATA/SMS/IMS/location Serving are separate.

These primitives never enable the radio or change APNs. The future coordinator
must respect live and durable user intent before admission, preserve deliberate
Off, and complete only already-admitted safe cleanup after cancellation. It must
also bind provider acknowledgments and service invocations to this boot, kernel
and modem generation. No phone reboot fallback is provided.

Run `python3 -B -m unittest discover -p 'test_*.py'` in this directory. The native
package also checks its installed isolated entry with invalid arguments, before
any device or runtime-state access.

`provider.py` observes runtime-module readiness separately. The coordinator must
journal an admission before starting one new service invocation, then persist
the pinned invocation/process/start-time owner. Admission requires the old
provider and its cgroup to be quiesced. Acknowledgment reuses the existing
immutable-module/complete-ELF-range parser on that exact invocation's journal,
with matching boot, kernel, controller and current Mission generation before
and after observation. A successful finite exit is valid after fresh startup
and complete ACKs; failed exits, stale processes, partial reads and leftover
cgroup processes cannot produce a receipt. This module issues no reset, radio,
service-start or service-restart commands. Its receipt does not establish
DATA, IMS, voice or location readiness, and ordinary boot policy is unchanged.

After the runtime firmware ACK, `discovery.py` checks the node 3 QRTR
directory and a read-only DMS operating mode query before Online can start.
With Cellular enabled it requires WDS, DMS and NAS. The low-power path
needs only DMS. Failure to discover services does not consume Online starts.

Only the observed early ten-service directory with the SDX55 router
present, unchanged for at least five seconds, can trigger rediscovery.
The coordinator rechecks ownership, generation and Cellular intent and
records admission before a single IPCR HELLO request. An interrupted
request is never repeated. After three minutes the coordinator continues
read-only checks every 30 seconds. A late healthy directory can proceed
without a firmware reload or radio reset.

If NetworkManager's saved settings are incomplete or its live WWAN
response is unreadable, discovery waits and checks policy again. The
two firmware services keep their original owners. Once the coordinator
records a request as `armed`, even a failed final policy check spends
the one request for that generation. The coordinator can still observe
a healthy directory later. A query process that cannot be reaped
prevents further admission.

`recovery.py` supplies the coordinator's kernel-action transaction layer. It
persists an immutable, generation-specific ticket atomically before spawning
the isolated writer. The child inherits the exact ownership lock and rechecks
the ticket, current board/kernel/controller, hardware admission, deadline and
Cellular intent before one versioned control write. Kernel counters distinguish
unconsumed refusals from consumed reset/startup; a lost reply is reconciled
without directly replaying it. Retirement completion requires the full kernel
DMA/join/handoff receipt. It does not establish firmware or service readiness.

The private journal cannot discard an unresolved action. Cancellation is not
a join receipt, and a surviving writer retains the ownership lock after its
parent closes it.

### Recovering a missed runtime firmware request

The modem can skip its ELF request if the runtime provider starts too long
after EFS. The coordinator samples submitted startup jobs every 500 ms and
checks the next firmware step after 250 ms. A service advancing from its
start condition to running during a query needs another stable observation.
The original job and deadline remain in force.

The firmware server reports a missed module only after its full 120-second
window, a verified server check, both configuration digest acknowledgments
and zero module requests. The server checks the listening socket for
queued requests at the deadline, including when a transfer used the rest
of the window. A pending datagram, ambiguous modem request, listener error
or exhausted service budget prevents this receipt. The coordinator rejects
older receipts without the empty queue check.

Recovery requires this explicit record from the
pinned process, a clean exit with no descendants, the same modem generation,
and no admitted downstream clients. The worker rechecks the evidence and
Cellular intent before issuing the generation-specific recovery command.
Missing logs, a partial transfer, a service failure or a registration delay
alone cannot authorize a reset. Older servers cannot produce this receipt.

Recovery uses the existing retirement and restart path. Two recoveries are
allowed before the line must qualify again. A supervisor restart preserves
this budget. A transient service query failure during resume drops readiness
until the coordinator verifies the same owners and cellular capabilities again.

A refused reset may already have stopped MHI interrupts. For a missed
firmware request, retry requires a live transport in the same generation
so the provider can be checked again. If the kernel leaves that transport
blocked, the journal keeps the failed ticket, its observed kernel status
and both firmware owners. A restart cannot use that record to start new
clients or issue a second reset. A completed retirement still allows the
normal handoff to the next generation.

During cleanup, the coordinator still submits a stop for each old service,
including clients the failed modem never started. If the unit had no prior
invocation, cgroup or job, the coordinator checks the submitted stop once
immediately. A pending job keeps its normal wait. Only a verified stop
receipt advances cleanup to the next service. The coordinator checks that
next step immediately and keeps the original deadline and reset budget.
A failed bus read leaves the same job recorded for reconciliation.

Hardware testing should check cold startup, repeated sleep, incoming calls,
SMS and a data request bound to the cellular interface.

`services.py` extends that same private journal with one generation-bound
systemd operation. Its explicit unit set excludes AudioPD and NetworkManager.
Only complete old-retirement receipts admit stopping old clients; starting
clients requires consumed current Mission, a stopped prior invocation and no
pending unit job. The manager call uses fail mode and is made once after durable
admission. Lost replies remain recorded. A lost stop reply cannot certify join
just because the process happened to exit; an unjoined method process never
produces a receipt. Absolute deadlines guard dispatch and unresolved waits;
owner and generation checks apply at both effect and completion boundaries.

Join proof uses cgroup v2's descendant-aware `populated` field, including for
the runtime provider. Empty top-level `cgroup.procs` alone is insufficient.
Fresh service receipts bind invocation, process/start identity and modem
generation, but do not establish business readiness. An already consumed
firmware startup may finish its EFS/runtime/intent-aware low-power handoff while
Cellular is Off; new ModemManager/IMS/voice startup remains suppressed. This
policy also applies when a failed firmware window is observed while offline.

Before dispatching a service start, the coordinator rechecks Cellular
policy. If the settings are unreadable, it keeps the current service
index, original deadline, attempt count and owners. When Cellular turns
off during that check, the next pass applies the normal off policy.
A query that cannot be reaped blocks progress. After the coordinator
records a dispatch, it must reconcile that job before any new attempt.

The internal `--operational-service-gate UNIT` entry is a read-only systemd
ExecCondition for the opt-in graph. It requires a pending durable start
for that unit, its exact submitted job, a fresh matching InvocationID and the
actual condition process PID, current Mission and Cellular policy. It briefly
waits for the coordinator's durable manager reply; it never writes the journal
or adopts an unknown job. An expired, completed or replaced admission cannot
start a unit.

After hardware retirement and the complete old-service join, the coordinator
can call `retire_ims_marker`. It also requires no pending execution grant and
no ModemManager bus owner. Only 81voltd's known empty root-private marker is
accepted: the helper preserves its inode under a generation-specific archive,
then removes the obsolete active name. It never replaces existing evidence.
The same operation safely resumes after interruption between link and unlink.
Directory identity, file identity and full retirement proof are rechecked
before unlink and receipt publication. Unknown marker contents remain intact.
This routine does not alter voice qualification or GNSS permission journals;
GNSS still needs its existing restore-only helper after fresh firmware.

Version-2 service tickets also pin the old cgroup path. A stopped unit may lose
its metadata through systemd garbage collection: the exact empty, inactive
metadata state is accepted only after the known stop job and the pinned old
subtree are joined. A cleared current cgroup never hides old descendants, and
a different invocation or partially cleared process identity is refused.

Completion observation grants no new effect. A current owned start that
actually ran within its deadline can be reconciled after a wait timeout or
Cellular Off; that receipt still does not enable the line or establish Serving.
A known finished start job with fully joined processes is journaled as rejected
and raises `ServiceRejected`. If a status read failed while the start was
pending, the coordinator can resume the same service step once that rejection
matches the current boot, modem generation and unit. It keeps the original
deadline and allows at most two retries. Each retry goes through the normal
ownership and Cellular policy checks. Firmware providers and the Online
radio command are ineligible for service retries. Unknown replies,
unjoined children and pending jobs retain ownership. An actual start
after its admission deadline never qualifies.

Readiness uses `busctl`'s distinct wire contracts: method replies contain a
body array, while property replies contain the value directly. Property arrays
must retain their nesting and cardinality. The client-local IMS status reader
binds subscription 0 and performs registration and service queries on that same
QRTR client before releasing it. Unbound queries return `InvalidOperation` on
this firmware even when IMS is registered. Missing, duplicate or failed status
reads do not establish readiness or trigger a reset of healthy hardware.

### Handset recovery check

One OnePlus 8 trial on 18 December 2026 delayed the first runtime provider
by 32 seconds. It used Linux 7.3.7 with the two-cell modem IOMMU map fix
from mobile-nixos `f6d9adc7` and the IMS registration change `dde1430`.
The first provider reported a missed request after the full window. The
second loader requested memory-debug mode. Both hardware retirements were
verified. The third modem generation acknowledged 603,100 bytes across
six module ranges and acquired all ten service owners on the same phone
boot. Cellular HTTPS and IMS voice and SMS registration passed.

The old EFS process reported an I/O error during the first reset. systemd
still listed that failed instance alongside a healthy third-generation EFS
process. Check the generation and invocation in the coordinator record
when investigating a failed unit. The lifecycle regression covers this
sequence and keeps the line unready until qualification succeeds.

An ordinary startup with the same components and no artificial delay
acknowledged all six ranges on the first attempt. All ten services were
ready by 84.69 seconds of uptime. In both successful loaders from the
recovery trial and in this ordinary startup, the first three requested
images were 37, 34 and 40. The debug loader requested only 37 and 40
before sending the mode 2 HELLO. This sequence helps identify the
failure in a trace. Only the explicit loader result admits debug recovery.
Both trials predate the immediate stop check for unused services.
A coordinator reopened in `waiting` or `ready` uses its durable journal and
existing owners without replaying startup.

A timed-out read of Cellular intent, owner state or IMS status withdraws
readiness until the next successful observation. A missing intent also
blocks new work. The coordinator retains the running generation and its
service receipts. Only a query whose child has been reaped takes the new
timeout path. A mutating command still uses its own dispatch and recovery
rules. This covers slow status checks on the supervisor side. A failed
voice relay still needs separate diagnosis.

Generation-specific ModemManager units use `Type=exec` without `BusName`.
systemd reserves a declared bus name for the lifetime of a loaded unit, so a
stopped generation would otherwise prevent loading a never-started generation
during cleanup. The coordinator waits for the fresh process to acquire the
unique ModemManager bus owner, verifies its PID against both current main and
exec PIDs, and rechecks the name and invocation before the startup receipt.
Missing bus ownership remains pending under the existing deadline. This does
not weaken service-stop job, cgroup or retired-generation proofs. The normal
non-operational service retains its existing D-Bus activation behavior.

The `operational-unit-loading` flake check loads two rendered generation units
using the real systemd verifier on x86. Executable paths are replaced for that
load-only check; ARM commands are neither built nor executed by it.

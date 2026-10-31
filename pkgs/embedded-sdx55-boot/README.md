# Embedded SDX55 boot and recovery primitives

The existing boot/debug-recovery entry retains its normal behavior. The new
generation adapter is source infrastructure for the optional retained owner;
no service starts it automatically.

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
parent closes it. This is a default-off source primitive; the complete service,
APN/intent and capability coordinator is not yet wired into either phone.

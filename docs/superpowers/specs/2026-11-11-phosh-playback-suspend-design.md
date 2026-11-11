# Shared playback suspend protection — proposed source design

Author: Jean Lucas <jean@4ray.co>

## Intent and evidence

Keep music playing with the screen locked, while allowing an idle phone to save
power once playback pauses/stops. Protect native applications and Waydroid through
the host audio session, without patches to individual apps or a polling daemon.

Read-only Chimera observation: authenticated idle owner:1.12 fired watch77 after
60.025962 seconds while VLC155488 was Playing with an uncorked stream at both
endpoints. SessionManager suspend and idle inhibition were false. The maintenance
blocker remained held and actual automatic policy disabled; no sleep was requested.
This establishes a policy gap, not an actual music-interrupting suspend. The prior
single GNOME idle cycle passed20.130588 seconds with exact restoration. It does not
qualify permanent automatic suspend.

## Approaches and recommendation

Recommended: extend existing PhoshSuspendManager using its existing
PhoshAudioManager/GVC connection and GNOME SessionManager suspend inhibition.
This reuses the policy owner already protecting hotspots and gives GSD the flag4
it consults while locked. It covers host playback without trusting optional MPRIS.
This is the implementer's recommendation, not an approach already approved by Jean.

A separate PipeWire/session helper would avoid a Phosh rebuild but adds another
policy owner, audio connection and lifecycle. MPRIS-only inhibition is smaller but
misses players without MPRIS and is unsuitable as the shared playback boundary.
Neither alternative is recommended for this first source slice.

## Source boundary

Use the exact current Phosh0.58.0 derivation h0ihmzsczw9scqjm01bp1asagj1vjdkh,
archive hash b936af34ebed15b29d4f941c48aa328a47da9c2e51cbf6ef89040a90f522ed73.
GVC revision d2442f455844e5292cb4a74ffc66ecc8d7595a9f is independently
materialized with the exact production NAR sha256-10n441b7m/mvQRdrmEsxGxqjKUWzjGvnzJy256NZN5s=.
Its update_sink_input currently discards pa_sink_input_info.corked.
Its gvc_mixer_stream_is_running means a pending volume operation, NOT playback.
Do not use that method to detect music.

Add a typed corked property to GVC sink inputs, updating it from each server
snapshot/change before any volume-operation early return. Explicitly distinguish
uninitialized state from known paused/playing. Initial enumeration, changes, removal
and audio-server reconnect must recompute the aggregate. GVC_STATE_READY alone
is insufficient: full-list and per-index callbacks share its outstanding counter.
Expose successful full sink-input enumeration for the current audio generation as
an explicit readiness seam. Null query operations and error end-of-list remain
unknown; a stale prior-context reply must not complete a new generation.

Extend PhoshSuspendManager to inhibit only suspend (flag4), not idle/display, while
at least one non-event, non-virtual client playback stream is known uncorked. Muted
or zero-volume playback still counts; no audio-level guessing. Pause/cork/removal
releases only the guard's own cookie once the complete current stream state is known.
At initial connection and every audio-server loss/reconnect/resync, acquire or
retain a provisional playback guard even if the prior state was idle and no cookie
was held. Unknown is not silence. Release only after a complete current enumeration
proves no eligible uncorked stream. If the backend remains unavailable, keep the
guard and report the failure rather than timing out into presumed idle. This is the
implementer's conservative default: temporary awake time is preferable to cutting
playback; unresolved recovery prevents qualification, not forced sleep.

Use cookie ownership correctly: the existing table has a file-descriptor destructor
even though it now stores SessionManager cookies. Correct that lifecycle in this
same manager: idempotent acquire/release, no close(cookie), remote Uninhibit for owned
cookies and cleanup on disposal. Preserve hotspot semantics and isolate its reason
from playback so releasing one cannot release the other. A failed/zero-cookie acquire
is not success. Reconcile on session-manager owner changes, invalidate old-owner
cookies and do not silently treat failed reacquisition as protected. Any unresolved
backend ownership/failure behavior blocks physical qualification/persistent rollout.
The scope includes a small SessionManager API extension: expose backend-owner
changes and checked release status (or an equivalent owned-token API). Store each
cookie with its unique backend owner/generation; do not send it to a replacement
owner through a moving well-known proxy, including owner changes during acquire /
release. Retain same-owner cookie ownership if Uninhibit fails; retry or reconcile
until acknowledged. Only confirmed owner disappearance retires old-generation
ownership without a remote acknowledgement. Failed acquire/release is never reported
as protected/clean. Preserve public callers unless explicitly migrated.

Apply the integration in shared nixos-instantnoodle Phosh configuration, not
host-named packages. In system/mobile/phosh-resume.nix append the patch after the
existing postPatch materializes GVC and applies the reconnect fix; patching bundled
GVC earlier would be discarded. Preserve all existing patches and tests. Keep new
patch/test material adjacent to existing shared Phosh patches/tests. Preserve the
unrelated daily-apps.nix change. No private configuration or mobile-nixos kernel edit.

## Scope, limitations and verification

This proposed approval is SOURCE ONLY: implementation, focused offline regression
checks and native ARM compilation. No phone deployment, desktop restart, setting
write, suspend, reset or reboot. No persistent auto-suspend enablement, calls-policy
change, modem change, new power claim or Crystal action. Phone tests require a later
concrete reviewed packet. Existing automatic-suspend trial approvals are consumed.

RED tests must exercise actual patched GVC/Phosh callbacks, not a reimplemented
policy: no streams, uncork/cork, removal, simultaneous players, volume-update race,
muted/zero volume, event and virtual streams, full-list versus per-index completion,
null query/error end-of-list and stale generation replies, disconnect/resync,
cookie acquire failure/duplicate release/disposal, same-owner release failure and
backend-owner changes during acquire/release.
Verify no descriptor is closed for a session cookie, and hotspot and playback tokens
remain independent. Show actual generated Nix patch ordering, run focused checks,
then build only natively on Ideal/Pyrocene with explicit ARM builders. No emulation.

Later physical qualification must prove playing prevents automatic sleep, paused
VLC releases protection, Waydroid playing/paused semantics behave correctly, display
still dims/blanks, and audio reconnection does not lose protection. An uncorked stream
that continuously produces silence may legitimately keep the guard held; do not
claim paused Waydroid savings until measured. Record any filter that would exclude a
real Waydroid client; do not add app-name allowlists or guess by process names.

Active/held calls, recording/microphone-only use, user activity resets, incoming
call/SMS under automatic policy and repeated cycles remain separate gates. Generic
capture protection can be a later source slice; this change must not imply those
paths are qualified. The existing maintenance blocker remains held meanwhile.

## Implementation clarification after source review

The approved design's original cookie-only release retry cannot resolve an unknown
transaction outcome: a server may create an inhibitor or remove it before its
reply times out. The implementation therefore assigns a private D-Bus caller to
each lease and closes that caller before completing ambiguous cleanup. Pinned
GNOME SessionManager 50.1 binds each inhibitor to the invocation sender and removes
it when that sender disappears. The normal shared session connection stays open.
Owner-specific destinations, independent reasons and the public legacy API remain.
A failed local caller close retains ownership for retry. This is a source-level
ownership correction within the approved scope; device behavior remains unqualified.

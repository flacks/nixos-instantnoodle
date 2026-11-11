# Shared Phosh playback suspend guard implementation plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Prevent GNOME automatic suspend during host audio playback while releasing protection after pause/stop, with the display timeout unchanged.

**Architecture:** Extend the existing Phosh suspend owner and shared GVC connection. Expose current-generation full enumeration readiness and eligible playback activity; keep session-inhibitor tokens bound to the unique backend that issued them.

**Tech Stack:** C, GLib/GObject/GIO, libpulse/GVC, shared Nix modules, callback regression harnesses.

**Spec:** ../specs/2026-11-11-phosh-playback-suspend-design.md (approved SHA08b5e5027f6aa8952f892198a3bd707caf4fb09e385a87e99f9b8eab36a090b7)

## Global constraints

- Source-only approval: code, focused offline tests, native ARM compilation. No deployment, phone mutation, restart or sleep test. All old trial approvals consumed.
- Author Jean Lucas <jean@4ray.co>. Preserve daily-apps.nix. Shared public nixos-instantnoodle only; no kernel/private-config edits or pushes.
- ARM builds only Ideal/Pyrocene, explicit builders/max-jobs0. x86 callback tests run natively on x86. No emulation.
- Unknown audio holds a provisional flag4 inhibitor; release only after successful complete current-generation enumeration. No display/idle inhibition, audio recording or process-name allowlists.
- Paused Waydroid, active calls/recording and physical daily use remain unqualified.

## Review focus

- A cork transition arriving during a volume operation must change playback protection (Task1).
- Per-index completion or failed/stale full-list callbacks cannot establish readiness (Task1).
- A backend owner change during acquisition/release cannot deliver an old cookie to a replacement service (Task2).
- Failed release retains the original owner/token; other reasons remain independently held (Task2/3).
- Audio-server loss while previously idle acquires protection until an authoritative new snapshot (Task3).

## Files and evidence

New package pkgs/phosh-playback-suspend owns gvc.patch, session.patch, suspend.patch, test-gvc.py, test-session.py, test-suspend.py and README.md. Shared module system/mobile/phosh-resume.nix applies patches after existing postPatch materializes GVC and runs focused checks at postBuild. Tests compile extracted actual callbacks or link the actual new production helper with external bus/audio leaves stubbed, never duplicate the reducer. External source/evidence stays in the existing artifact tree; generated fixtures/binaries do not enter git.

### Task 1: GVC playback truth

**Files:** Create pkgs/phosh-playback-suspend/gvc.patch and test-gvc.py.
**Consumes:** Exact GVCd2442f455844e5292cb4a74ffc66ecc8d7595a9f after existing reconnect.patch.
**Produces:** GvcMixerStream read-only is-corked property/getter/setter; GvcMixerControl read-only playback-ready/playback-active booleans and getters. Active means any non-event, non-virtual uncorked sink input; muted/zero volume still counts. Initial/failed context and incomplete/error full lists are not ready.

- [x] Write and run first RED callback test proving corked changes are not currently represented; failure must name missing playback state, not a harness typo.
- [x] Add typed corked state; run RED→GREEN for existing-stream updates during volume operations and initial new-stream state.
- [x] Add aggregate playback-active, with event/virtual filters; test pause with retained stream, multiple players, removal, mute and zero volume.
- [x] Add successful full-list playback-ready distinct from shared n_outstanding/GVC_STATE_READY; test per-index completion, null operations, eol<0, stale context and reconnect initial unknown.
- [x] Run python3 -B pkgs/phosh-playback-suspend/test-gvc.py <materialized-source>. Expected: all actual-callback cases pass with warnings as errors and sanitizers; existing gvc-reconnect test also passes.
- [x] Commit bounded task as feat(phosh): expose authoritative playback activity in GVC.

### Task 2: Owner-bound session cookies

**Files:** Create pkgs/phosh-playback-suspend/session.patch and test-session.py.
**Consumes:** PhoshSessionManager private proxy; unique D-Bus owner identity.
**Produces:** Owner-change notification and checked unique-owner acquire/release API, preserving existing callers. Tokens retain cookie+unique owner. Never send old-owner tokens to replacement through a moving well-known name.

- [x] Write RED for loss of Uninhibit result/owner binding in existing public wrappers.
- [x] Add owner visibility and checked acquire/release; exercise actual GIO call destination using a private test bus and two controlled service owners where practical.
- [x] Test owner replacement during acquire/release, zero-cookie acquire, same-owner release error, confirmed owner disappearance and no close(cookie). Keep failed ownership until acknowledged or confirmed old-owner disappearance.
- [x] Run python3 -B pkgs/phosh-playback-suspend/test-session.py <materialized-source>. Expected: all ownership cases pass and no token reaches the replacement service.
- [x] Commit as fix(phosh): bind suspend inhibitors to their session owner.

### Task 3: Shared playback guard and Nix integration

**Files:** Create suspend.patch, test-suspend.py, README.md; modify system/mobile/phosh-resume.nix.
**Consumes:** Task1 playback-ready/active; Task2 owner-bound token API.
**Produces:** Existing PhoshSuspendManager holds independent playback/hotspot reasons, with provisional playback inhibition on initial/resync unknown state. All signal/retry/lifetime ownership is session scoped and released correctly on disposal. Failed acquisition is visibly unresolved, not reported protected.

- [x] Write RED for idle timer eligibility during uncorked playback; compile and run actual guard callback with external audio/bus boundary stubs.
- [x] Integrate playback aggregate and reconnect unknown handling; tests cover independent hotspot/playback reasons, idempotent callbacks, owner replacement, failed acquire/release, removal/disposal and no display idle flag.
- [x] Add shared module patch application after existing GVC replacement/reconnect postPatch and build-time tests; prove generated patch ordering and option evaluation.
- [x] Run all new callback suites plus affected existing reconnect/proximity/lockscreen/resume checks. Expected: all focused suites pass; report unrelated canonical-suite limitations rather than inventing a repository-wide pytest runner.
- [x] Build only the exact Phosh package natively on Ideal/Pyrocene with explicit builders and max-jobs0; no full-system realization or phone action. Capture derivation/source/log identities.
- [x] Commit as feat(phosh): inhibit automatic suspend during audio playback.
- [x] Obtain one fresh whole-branch review of source+tests+native result; handle substantive findings with RED→GREEN tests. No publish, integration or phone rollout without its separate concrete reviewed action.


### Final review correction

One Important finding: cookie-only retries cannot resolve a state-changing reply
lost to a transport timeout. Retire a private per-lease caller, using GNOME's
sender-disappearance cleanup, and preserve the ordinary shared connection.

- [x] Reproduce uncertain acquire and release against the prior implementation.
- [x] Cover caller retirement, pause/disposal and an independently held hotspot.
- [x] Verify the final focused suites and native ARM package after the correction.
- [x] Record the one root fix pass and commit it; no second review loop or rollout.

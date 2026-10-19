#include <assert.h>
#include <stdio.h>
#include "route-controller.h"

static bool observe_now(CadRouteController *c, bool muted)
{
    CadRouteObservation observation;

    return cad_route_observation_begin(c, &observation) &&
        cad_route_observe_muted(c, &observation, muted);
}

static void route_and_mute_overlap(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_PREPARE);
    assert(a.route == CAD_ROUTE_BLUETOOTH);
    assert(cad_route_set_muted(&c, true));
    /* Source changes are observations, not new microphone requests. */
    assert(!observe_now(&c, false));
    assert(c.muted);
    assert(c.route == CAD_ROUTE_UNKNOWN);
    assert(!cad_route_next(&c, &(CadRouteAction){0}));
    /* PREPARE acknowledgment includes replacement-source/link readiness. */
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(a.muted);
    assert(cad_route_complete(&c, a.serial, true));
    assert(c.route == CAD_ROUTE_BLUETOOTH && c.muted);
    assert(!cad_route_next(&c, &a));
}

static void stale_observation_cannot_replace_a_mute_request(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_set_muted(&c, true));
    assert(!observe_now(&c, false));
    assert(c.muted);
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(a.muted);
    assert(cad_route_complete(&c, a.serial, true));
    /* A later external change on the stable source is GNOME Sound intent. */
    assert(observe_now(&c, false));
    assert(!c.muted);
    /* Also propagate that request to a host-PCM software mute executor. */
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(!a.muted);
}

static void superseded_preparation_drains_before_replacement(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, true));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_PREPARE);
    assert(cad_route_select(&c, CAD_ROUTE_SPEAKER, true));
    assert(!cad_route_next(&c, &(CadRouteAction){0}));
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(c.route == CAD_ROUTE_UNKNOWN && c.muted);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_PREPARE);
    assert(a.route == CAD_ROUTE_SPEAKER);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(a.muted);
    assert(cad_route_complete(&c, a.serial, true));
    assert(c.route == CAD_ROUTE_SPEAKER && c.muted);
}

static void hangup_drains_and_rejects_late_callbacks(void)
{
    CadRouteController c;
    CadRouteAction a;
    uint64_t old_serial;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_PREPARE);
    old_serial = a.serial;
    cad_route_end(&c);
    assert(!cad_route_set_muted(&c, false));
    assert(!cad_route_select(&c, CAD_ROUTE_SPEAKER, true));
    assert(!cad_route_begin(&c, 2, CAD_ROUTE_EARPIECE, false));
    assert(!cad_route_next(&c, &(CadRouteAction){0}));
    assert(cad_route_complete(&c, old_serial, true));
    assert(c.route == CAD_ROUTE_UNKNOWN);
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_RELEASE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(!cad_route_next(&c, &a));
    assert(cad_route_begin(&c, 2, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_SPEAKER, false));
    assert(cad_route_next(&c, &a));
    assert(!cad_route_complete(&c, old_serial, true));
    assert(c.in_flight);
}

static void headset_loss_restores_last_native_route_and_mute(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_SPEAKER, true));
    assert(!cad_route_select(&c, CAD_ROUTE_BLUETOOTH, false));
    assert(!cad_route_next(&c, &a));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    for (unsigned i = 0; i < 3; i++) {
        assert(cad_route_next(&c, &a));
        assert(cad_route_complete(&c, a.serial, true));
    }
    assert(c.route == CAD_ROUTE_BLUETOOTH);
    cad_route_headset_lost(&c);
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_PREPARE);
    assert(a.route == CAD_ROUTE_SPEAKER);
    assert(cad_route_complete(&c, a.serial, true));
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(a.muted);
    assert(cad_route_complete(&c, a.serial, true));
    assert(c.route == CAD_ROUTE_SPEAKER && c.muted);
}

static void reconnect_does_not_replay_old_work(void)
{
    CadRouteController c;
    CadRouteAction a;
    uint64_t old_serial;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    assert(cad_route_next(&c, &a));
    old_serial = a.serial;
    cad_route_disconnect(&c);
    assert(c.route == CAD_ROUTE_UNKNOWN && c.failed);
    assert(!cad_route_next(&c, &a));
    assert(!cad_route_complete(&c, old_serial, true));
    assert(!cad_route_begin(&c, 2, CAD_ROUTE_EARPIECE, false));
    /* A socket reconnect is insufficient. The executor must first prove
     * that the old paired hardware owner has drained or been requalified.
     */
    assert(cad_route_reset_drained(&c));
    assert(cad_route_begin(&c, 2, CAD_ROUTE_EARPIECE, true));
    assert(!cad_route_next(&c, &a));
    assert(cad_route_select(&c, CAD_ROUTE_SPEAKER, false));
    assert(cad_route_next(&c, &a));
    assert(!cad_route_complete(&c, old_serial, true));
    assert(c.in_flight && c.muted);
}

static void failed_drain_does_not_enable_native_microphone(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    assert(cad_route_next(&c, &a));
    assert(!cad_route_reset_drained(&c));
    assert(cad_route_complete(&c, a.serial, false));
    assert(c.failed && c.route == CAD_ROUTE_UNKNOWN);
    cad_route_headset_lost(&c);
    assert(!cad_route_next(&c, &a));
    assert(!cad_route_set_muted(&c, false));
    assert(!cad_route_select(&c, CAD_ROUTE_SPEAKER, false));
}

static void mute_changes_during_apply_settle_before_publishing(void)
{
    CadRouteController c;
    CadRouteAction a;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
    for (unsigned i = 0; i < 2; i++) {
        assert(cad_route_next(&c, &a));
        assert(cad_route_complete(&c, a.serial, true));
    }
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(!a.muted);
    assert(cad_route_set_muted(&c, true));
    assert(cad_route_complete(&c, a.serial, true));
    assert(c.route == CAD_ROUTE_UNKNOWN);
    assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_APPLY_MUTE);
    assert(a.muted);
    assert(cad_route_complete(&c, a.serial, true));
    assert(c.route == CAD_ROUTE_BLUETOOTH && c.muted);
    assert(!cad_route_next(&c, &a));
}

static void delayed_source_read_cannot_unmute_after_confirmation(void)
{
    CadRouteController c;
    CadRouteAction a;
    CadRouteObservation observation;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    /* An unmuted source read began here, before the explicit request. */
    assert(cad_route_observation_begin(&c, &observation));
    assert(cad_route_set_muted(&c, true));
    assert(cad_route_next(&c, &a));
    assert(cad_route_complete(&c, a.serial, true));
    assert(!cad_route_observe_muted(&c, &observation, false));
    assert(c.muted);
    assert(!cad_route_next(&c, &a));
}

static void headset_reselection_cannot_cancel_required_drain(void)
{
    for (unsigned completed = 1; completed <= 3; completed++) {
        CadRouteController c;
        CadRouteAction a;

        cad_route_init(&c);
        assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
        assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
        for (unsigned i = 0; i < completed; i++) {
            assert(cad_route_next(&c, &a));
            assert(cad_route_complete(&c, a.serial, true));
        }
        if (completed < 3)
            assert(cad_route_next(&c, &a));
        if (completed == 1)
            assert(cad_route_select(&c, CAD_ROUTE_SPEAKER, false));
        cad_route_headset_lost(&c);
        assert(cad_route_select(&c, CAD_ROUTE_BLUETOOTH, true));
        if (completed < 3)
            assert(cad_route_complete(&c, a.serial, true));
        assert(c.route == CAD_ROUTE_UNKNOWN);
        assert(cad_route_next(&c, &a) && a.kind == CAD_ROUTE_QUIESCE);
    }
}

static void only_fresh_observations_can_supply_external_intent(void)
{
    CadRouteController c;
    CadRouteObservation older, latest;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_observation_begin(&c, &older));
    assert(cad_route_set_muted(&c, false));
    assert(!cad_route_observe_muted(&c, &older, true));
    assert(cad_route_observation_begin(&c, &older));
    assert(cad_route_observation_begin(&c, &latest));
    assert(!cad_route_observe_muted(&c, &older, true));
    assert(cad_route_observe_muted(&c, &latest, false));
    assert(!cad_route_observe_muted(&c, &latest, true));
    assert(!c.muted);
}

static void requalification_invalidates_old_idle_observations(void)
{
    CadRouteController c;
    CadRouteObservation old;

    cad_route_init(&c);
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(cad_route_observation_begin(&c, &old));
    cad_route_disconnect(&c);
    assert(cad_route_reset_drained(&c));
    /* Even reusing a call number must not resurrect a previous source read. */
    assert(cad_route_begin(&c, 1, CAD_ROUTE_EARPIECE, false));
    assert(!cad_route_observe_muted(&c, &old, true));
    assert(!c.muted);
}

int main(void)
{
    route_and_mute_overlap();
    stale_observation_cannot_replace_a_mute_request();
    superseded_preparation_drains_before_replacement();
    hangup_drains_and_rejects_late_callbacks();
    headset_loss_restores_last_native_route_and_mute();
    reconnect_does_not_replay_old_work();
    failed_drain_does_not_enable_native_microphone();
    mute_changes_during_apply_settle_before_publishing();
    delayed_source_read_cannot_unmute_after_confirmation();
    headset_reselection_cannot_cancel_required_drain();
    only_fresh_observations_can_supply_external_intent();
    requalification_invalidates_old_idle_observations();
    puts("Twelve route transaction cases passed.");
    return 0;
}

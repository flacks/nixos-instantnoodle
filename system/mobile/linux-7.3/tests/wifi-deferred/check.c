// SPDX-License-Identifier: GPL-2.0
/* Appended to the existing single-station fixture by check.py. */
#include <stddef.h>
#define CONFIG_PM 1
#define msleep(ms) assert((ms) == 300 && radio->ab->wifi_wow_active && radio->conf_mutex)
#define EPROBE_DEFER 517
#define NL80211_IFTYPE_STATION 1
#define dev_dbg(...) ((void)0)
#undef WARN_ON
static bool checked_warning(bool v) { assert(!v); return v; }
#define WARN_ON(v) checked_warning(v)
#define WARN(a, ...) ((void)0)
#define wait_for_device_probe() ((void)0)
#define driver_deferred_probe_trigger() assert(!defer_all_probes)
#define hw_to_local(h) ((struct ieee80211_local *)((char *)(h) - offsetof(struct ieee80211_local, hw)))
#define trace_api_restart_hw(a) ((void)0)
#define trace_drv_start(a) ((void)0)
#define trace_drv_return_int(a,b) ((void)0)
#define wiphy_info(...) ((void)0)
#define smp_mb() ((void)0)
#define barrier() ((void)0)
#define mb() ((void)0)
#define ieee80211_sdata_running(s) ((s)->flags != 0)
#define ieee80211_stop_queues_by_reason(hw,q,r,f) assert(blocked)
#define queue_work(q,w) assert(++restarts == 1 && local->in_reconfig)
#undef cancel_work_sync
#define cancel_work_sync(w) assert(!restarts)
#define drv_resume(l) (++resume_calls, ath11k_wow_op_resume(&(l)->hw))
#define ieee80211_wake_queues_by_reason(hw,q,r,f) do { assert((hw) && blocked); blocked = false; } while (0)
#define ieee80211_sta_restart(s) (++station_runs)
#define ieee80211_reconfig_roc(l) ((void)0)
#define wiphy_work_queue(w,x) ((void)0)
#define ieee80211_add_virtual_monitor(l,x) assert(false)
#define ieee80211_flush_completed_scan(l,err) (++scans)
#define mod_timer(t,x) (++timers)
#define drv_reconfig_complete(l,t) completed(l,t)
static void drv_stop(struct ieee80211_local *local, bool suspend)
{
    assert(!suspend && local->started && !local->open_count && !radio->ab->is_reset);
    assert(list_empty(&radio->arvifs) && radio->state == ATH11K_STATE_ON);
    radio->state = ATH11K_STATE_OFF;
    local->started = false;
}
static int scans, timers, station_runs, resume_calls, completions;
static bool defer_all_probes, blocked;
static int try_probe(void);
static void upload(struct ieee80211_local *);
static void completed(struct ieee80211_local *, enum ieee80211_reconfig_type);
static int wait_for_completion_timeout(int *v, int t)
{
    assert(v == &radio->ab->reconfigure_complete && t == 10*HZ);
    assert(radio->ab->recovery_start == 1 && halts == 1);
    assert(try_probe() == 0 && blocked);
    waits++;
    return !wait_expired;
}
static int wait_on_bit_timeout(unsigned long *flags, int b, int task, int t);

/* CALLBACKS */

static int wait_on_bit_timeout(unsigned long *flags, int b, int task, int t)
{
    assert(test_bit(b, flags) && task == TASK_UNINTERRUPTIBLE && t == 5*HZ);
    assert(!radio->conf_mutex && radio->state == ATH11K_STATE_ON);
    if (worker_time) {
        radio->ab->is_reset = true;
        ath11k_core_post_reconfigure_recovery(radio->ab);
        assert(!test_bit(b, flags));
    }
    return worker_time == 1 ? 0 : -EAGAIN;
}

static void upload(struct ieee80211_local *l)
{
    struct ath11k *ar = l->hw.priv;
    struct ath11k_vif *arvif = l->interfaces->vif.drv_priv;
    assert(!bad_link && list_empty(&ar->arvifs));
    /* ATTACH */
    arvif->vif = &l->interfaces->vif;
    arvif->is_up = true;
    arvif->vdev_type = WMI_VDEV_TYPE_STA;
    assert(!bad_link && arvif->list.prev == &ar->arvifs && arvif->list.next == &ar->arvifs);
}

static void completed(struct ieee80211_local *l, enum ieee80211_reconfig_type type)
{
    assert(++completions == 1);
    if (type == IEEE80211_RECONFIG_TYPE_RESTART) {
        assert(blocked && waits == 1 && commands == 1 && !defer_all_probes && l->in_reconfig);
        ath11k_mac_op_reconfig_complete(&l->hw, type);
    } else {
        assert(!blocked && !halts && !restarts);
    }
}

enum order { CLEAN, LEGACY, MISSING, LATE, NORMAL, EARLY, BOUNDARY, FAIL_FW, FAIL_START, UNREGISTER, CLOSED };
static void exercise(enum order order)
{
    struct ath11k_base ab = { .wifi_wow_active = order != LEGACY, .num_radios = 1,
        .reset_count = 1, .hw_params.support_fw_mac_sequence = true };
    struct ath11k ar = { .ab = &ab, .state = ATH11K_STATE_ON, .pdev = ab.pdevs };
    struct ath11k_vif vif;
    struct ieee80211_sub_if_data sta = { .flags = 1, .vif = { &vif, 0, NL80211_IFTYPE_STATION } };
    struct ieee80211_local l = { .interfaces = &sta, .hw = { &ar, sizeof(vif) },
        .open_count = 1, .suspended = true, .wowlan = true, .started = true };
    ar.hw = &l.hw;
    ab.pdevs[0].ar = radio = &ar;
    target = &sta.vif;
    offload = order == CLEAN ? 0 : -EAGAIN;
    worker_time = order == BOUNDARY ? 2 : order >= NORMAL;
    wait_expired = order == FAIL_FW;
    start_err = order == FAIL_START ? -EAGAIN : 0;
    halts = restarts = warns = bad_link = resumes = commands = waits = late = 0;
    scans = timers = station_runs = resume_calls = completions = 0;
    INIT_LIST_HEAD(&ar.arvifs);
    upload(&l);
    blocked = true;
    device_block_probing();
    assert(try_probe() == -EPROBE_DEFER);
    assert(ieee80211_resume_restart_hw(&l.hw) == -EINVAL);
    l.resuming = true;
    l.open_count = 2;
    assert(ieee80211_resume_restart_hw(&l.hw) == -EINVAL);
    l.open_count = 1;
    sta.vif.type = 2;
    assert(ieee80211_resume_restart_hw(&l.hw) == -EOPNOTSUPP);
    sta.vif.type = NL80211_IFTYPE_STATION;
    l.resuming = false;
    assert(!restarts && !resumes && !l.wow_restart_pending);
    if (order == LEGACY) {
        assert(ath11k_wow_op_resume(&l.hw) == 1 && !l.wow_restart_pending);
        assert(!halts && !resumes && !restarts && !ar.dev_flags);
        return;
    }
    if (order == EARLY) {
        ab.is_reset = true;
        ath11k_core_post_reconfigure_recovery(&ab);
    }
    int rc = ieee80211_reconfig(&l);
    assert(!ar.conf_mutex && !ab.wifi_wow_active && !l.wowlan && !l.resuming);
    assert(!commands && !waits && resume_calls == 1);
    if (order == CLEAN) {
        assert(rc == 0 && !blocked && !l.suspended && !l.in_reconfig && l.started);
        assert(!halts && !restarts && !resumes && scans == 1 && timers == 1 && station_runs == 1);
        return;
    }
    if (order == MISSING || order == LATE) {
        assert(rc == -ETIMEDOUT && !ar.dev_flags && !l.wow_restart_pending);
        assert(!halts && !resumes && !restarts && ar.arvifs.next == &vif.list);
        if (order == LATE) {
            ath11k_core_post_reconfigure_recovery(&ab);
            assert(restarts == 1 && halts == 1 && list_empty(&ar.arvifs));
        }
        return;
    }
    assert(rc == 0 && l.wow_restart_pending && l.in_reconfig && l.suspended && !l.started);
    assert(halts == 1 && resumes == 1 && restarts == 1 && list_empty(&ar.arvifs));
    assert(test_bit(ATH11K_FLAG_WOW_RECONFIG, &ar.dev_flags));
    assert(blocked && !station_runs && !completions && !timers && !scans && !ab.recovery_start);
    device_unblock_probing();
    if (order == CLOSED || order == UNREGISTER) {
        l.open_count = 0;
        sta.flags = 0;
        if (order == UNREGISTER) {
            /* UNREGISTER */
        }
    }
    rc = ieee80211_reconfig(&l);
    assert(!l.wow_restart_pending && !l.in_reconfig && !l.resuming && !l.suspended && !blocked);
    assert(resume_calls == 1 && restarts == 1 && halts == 1 && !late && scans == 1);
    if (order == UNREGISTER) {
        assert(!rc && !commands && !waits && !completions && !l.started);
        return;
    }
    if (order == CLOSED) {
        assert(!rc && !station_runs && !l.started);
        assert(!ab.is_reset && ab.reset_complete == 1 && !ar.dev_flags);
        assert(waits == 1 && commands == 1 && completions == 1);
        assert(ar.state == ATH11K_STATE_OFF && list_empty(&ar.arvifs));
        assert(!drv_start(&l) && l.started && ar.state == ATH11K_STATE_ON);
        upload(&l);
        assert(waits == 1 && commands == 2 && !bad_link);
        return;
    }
    assert(ab.recovery_start == 1 && waits == 1 && commands == !wait_expired);
    assert(rc == (wait_expired ? -ETIMEDOUT : start_err));
    if (rc) {
        assert(!l.started && !station_runs && !completions && !timers && !sta.flags);
        assert(l.reconfig_failure && !ar.dev_flags && ar.state == ATH11K_STATE_OFF);
        drv_remove_interface(&l, &sta);
        upload(&l);
        return;
    }
    assert(!ar.dev_flags && ar.state == ATH11K_STATE_ON && !ab.is_reset && ab.reset_complete == 1);
    assert(l.started && station_runs == 1 && completions == 1 && timers == 1);
}

int main(void)
{
    for (int i = CLEAN; i <= CLOSED; ++i)
        exercise(i);
    puts("PASS normal WoW, unmodified legacy request, missing and late worker");
    puts("PASS worker first, callback first and timeout boundary, one restart after probe release");
    puts("PASS failed firmware wait, failed setup, unregister, close and reopen");
}

// SPDX-License-Identifier: GPL-2.0
/* One active station, deterministic recovery order, no hardware access. */
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
enum { ATH11K_STATE_ON, ATH11K_STATE_OFF, ATH11K_STATE_RESTARTING,
       ATH11K_STATE_RESTARTED, ATH11K_STATE_WEDGED, ATH11K_STATE_FTM };
struct list_head { struct list_head *next, *prev; };
struct ath11k_vif { struct list_head list; };
struct ath11k_pdev { struct ath11k *ar; };
struct ath11k_base {
    struct ath11k *pdevs_active[1];
    bool wifi_wow_active, wifi_wow_blocked;
    int num_radios, driver_recovery;
    struct ath11k_pdev pdevs[1];
};
struct ath11k {
    struct ath11k_base *ab;
    int pdev_idx, conf_mutex, state, num_created_vdevs, allocated_vdev_map;
    struct list_head arvifs;
};
struct ieee80211_hw { struct ath11k *priv; int vif_data_size; };
struct ieee80211_chanctx { bool driver_present; };
struct ieee80211_sub_if_data {
    int flags;
    struct { struct ath11k_vif *drv_priv; int valid_links; } vif;
};
struct ieee80211_local {
    bool resuming, suspended, in_reconfig, reconfig_failure;
    struct ieee80211_sub_if_data *interfaces, *monitor_sdata;
    struct ieee80211_chanctx *chanctx_list;
    struct ieee80211_hw hw;
    struct { void (*remove_interface)(struct ieee80211_hw *, void *); } *ops;
};
static int offload, bad_link, restarts, warns, halts;
static bool fail_start_while_waiting;
static struct ath11k *radio;
static void take_lock(int *lock)
{
    /* The worker passed the unlocked check, then the driver's start
     * failed before that worker could take conf_mutex. */
    if (fail_start_while_waiting) {
        radio->state = ATH11K_STATE_OFF;
        fail_start_while_waiting = false;
    }
    assert(++*lock == 1);
}
#define mutex_lock(m) take_lock(m)
#define mutex_unlock(m) assert(--*(m) == 0)
#define WRITE_ONCE(a,b) ((a) = (b))
#define fallthrough __attribute__((fallthrough))
#define ath11k_dbg(...) ((void)0)
#define ath11k_warn(...) (warns++)
#define dev_info(...) ((void)0)
#define ath11k_hif_resume(a) 0
#define ath11k_hif_irq_enable(a) ((void)0)
#define ath11k_hif_ce_irq_enable(a) ((void)0)
#define ath11k_dp_rx_pktlog_start(a) 0
#define ath11k_wow_wakeup(a) 0
#define ath11k_wow_nlo_cleanup(a) 0
#define ath11k_wow_clear_hw_filter(a) 0
#define ath11k_wow_protocol_offload(a,b) offload
#define ath11k_wow_set_keepalive(a,b,c) 0
#define CHECK_DATA_CORRUPTION(test, ...) ((test) ? (bad_link = __LINE__, true) : false)
#define IEEE80211_SDATA_IN_DRIVER 1
#define check_sdata_in_driver(s) ((s)->flags & IEEE80211_SDATA_IN_DRIVER)
#define list_for_each_entry(s,head,member) for ((s) = *(head); (s); (s) = NULL)
#define ieee80211_restart_hw(a) (restarts++)
#define complete(p) (++*(p))
#define might_sleep() ((void)0)
#define lockdep_assert_wiphy(a) ((void)0)
#define ieee80211_flush_completed_scan(a,b) ((void)0)
#define ieee80211_sched_scan_end(a) ((void)0)
#define ieee80211_debugfs_recreate_netdev(a,b) ((void)0)
#define rcu_access_pointer(a) (a)
#define trace_drv_remove_interface(a,b) ((void)0)
#define trace_drv_return_void(a) ((void)0)

#define list_for_each_safe(pos, n, head) \
    for (pos = (head)->next, n = pos->next; pos != (head); pos = n, n = pos->next)
#define __list_del_entry_valid(node) \
    ((node)->next->prev == (node) && (node)->prev->next == (node))
#define lockdep_assert_held(m) assert(*(m))
#define ath11k_mac_scan_finish(ar) ((void)0)
#define ath11k_mac_peer_cleanup_all(ar) ((void)0)
#define cancel_delayed_work_sync(work) ((void)0)
#define cancel_work_sync(work) ((void)0)
#define rcu_assign_pointer(p, v) ((p) = (v))
#define synchronize_rcu() ((void)0)
#define spin_lock_bh(lock) ((void)0)
#define spin_unlock_bh(lock) ((void)0)
#define idr_init(idr) (halts++)

/* CALLBACKS */

static void attach(struct ath11k *ar, struct ath11k_vif *arvif)
{
    /* RESET */
    /* INIT */
    /* ADD */
}

enum order { CLEAN, CRASH_FIRST, WORKER_FIRST, START_FIRST, DURING_START, DETACH_FIRST };
static void replay(enum order order)
{
    struct ath11k_base ab = { .wifi_wow_active = true, .num_radios = 1 };
    struct ath11k ar = { .ab = &ab, .state = ATH11K_STATE_ON };
    struct ath11k_vif vif;
    struct ieee80211_sub_if_data sta = { .flags = 1, .vif.drv_priv = &vif };
    struct ieee80211_sub_if_data *sdata = &sta;
    struct ieee80211_local l = { .interfaces = sdata, .hw = { &ar, sizeof(vif) } };
    struct ieee80211_local *local = &l;
    ab.pdevs[0].ar = radio = &ar;
    offload = order == CLEAN ? 0 : -EAGAIN;
    halts = restarts = warns = bad_link = 0;
    INIT_LIST_HEAD(&ar.arvifs);
    attach(&ar, &vif);
    assert(!bad_link);
    if (order == CRASH_FIRST) {
        ath11k_core_post_reconfigure_recovery(&ab);
        assert(halts == 1 && restarts == 1 && ar.arvifs.next == &ar.arvifs);
        return;
    }
    int rc = ath11k_wow_op_resume(&local->hw);
    assert(!ar.conf_mutex && !ab.wifi_wow_active);
    if (order == CLEAN) {
        assert(!rc && ar.state == ATH11K_STATE_ON && ar.arvifs.next == &vif.list);
        return;
    }
    assert(rc == 1 && ar.state == ATH11K_STATE_RESTARTING);
    if (order == DETACH_FIRST) {
        /* Counterfactual only, not a proposed call site for core_halt. */
        mutex_lock(&ar.conf_mutex);
        ath11k_core_halt(&ar);
        mutex_unlock(&ar.conf_mutex);
    }
    if (order == START_FIRST)
        ar.state = ATH11K_STATE_OFF;
    if (order == DURING_START) {
        ar.state = ATH11K_STATE_RESTARTED;
        fail_start_while_waiting = true;
    }
    int count = warns;
    ath11k_core_post_reconfigure_recovery(&ab);
    assert(!fail_start_while_waiting && ab.driver_recovery == 1);
    assert(warns == count + (order == DURING_START));
    assert(!restarts && halts == (order == DETACH_FIRST));
    ar.state = ATH11K_STATE_OFF;
    ieee80211_handle_reconfig_failure(local);
    assert(!sta.flags && local->reconfig_failure);
    drv_remove_interface(local, sdata);
    /* CLEAR */
    attach(&ar, &vif);
    if (order == DETACH_FIRST) {
        assert(!bad_link && vif.list.prev == &ar.arvifs && vif.list.next == &ar.arvifs);
    } else {
        assert(bad_link && ar.arvifs.next == &vif.list);
        assert(ar.arvifs.next->prev == ar.arvifs.next);
    }
    assert(!ar.conf_mutex);
    radio = NULL;
}
int main(void)
{
    for (int i = CLEAN; i <= DETACH_FIRST; ++i)
        replay(i);
    puts("PASS clean resume and ordinary crash controls");
    puts("REPRODUCED stale link on three failed-restart schedules");
    puts("PASS early unlink control and OFF warning on state change while waiting");
}

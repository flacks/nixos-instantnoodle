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
struct ieee80211_vif { int marker; };
struct ath11k_vif {
    struct list_head list;
    struct ieee80211_vif *vif;
    int is_up, vdev_type;
};
struct ath11k_pdev { struct ath11k *ar; };
struct ath11k_base {
    struct ath11k_pdev *pdevs_active[1];
    struct { bool current_cc_support, support_fw_mac_sequence; } hw_params;
    bool is_reset;
    int recovery_start, recovery_start_count, reconfigure_complete;
    int recovery_count, reset_count, reset_complete, fail_cont_count;
    bool wifi_wow_active, wifi_wow_blocked;
    int num_radios, driver_recovery;
    struct ath11k_pdev pdevs[1];
};
struct ath11k {
    unsigned long dev_flags;
    struct ath11k_pdev *pdev;
    char alpha2[2];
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

static struct ath11k *radio;
static struct ieee80211_vif *target;
static int start_err, resumes, commands, waits, worker_time, wait_expired, late;
static void take_lock(int *lock)
{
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
static struct ath11k_vif *entry(struct list_head *head)
{
    return head->next == head ? NULL : (struct ath11k_vif *)head->next;
}
#define list_for_each_entry(s,h,m) for ((s) = _Generic((h), struct list_head *: entry, \
    struct ieee80211_sub_if_data **: first_station, struct ieee80211_chanctx **: first_ctx)(h); (s); (s) = NULL)
static struct ieee80211_sub_if_data *first_station(struct ieee80211_sub_if_data **s) { return *s; }
static struct ieee80211_chanctx *first_ctx(struct ieee80211_chanctx **c) { return *c; }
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

enum ieee80211_reconfig_type { IEEE80211_RECONFIG_TYPE_RESTART };
enum { ATH11K_FLAG_WOW_HANDOFF, ATH11K_FLAG_WOW_RECONFIG, WMI_VDEV_TYPE_STA };
#define list_empty(h) ((h)->next == (h))
#define list_is_singular(h) (!list_empty(h) && (h)->next == (h)->prev)
#define list_first_entry(h,t,f) entry(h)
#define ath11k_ftm_mode 0
#define WARN_ON(a) assert(!(a))
#define ath11k_mac_drain_tx(a) ((void)0)
#define ath11k_reg_set_cc(a) ((void)0)
#define ieee80211_wake_queues(a) ((void)0)
#define ieee80211_hw_restart_disconnect(a) (late++)
#define atomic_inc_return(v) (++*(v))
#define atomic_set(v,x) (*(v) = (x))
#define atomic_dec(v) (--*(v))
#define HZ 1000
#define TASK_UNINTERRUPTIBLE 2
#define ATH11K_RECONFIGURE_TIMEOUT_HZ (10*HZ)
#define test_bit(b,f) ((*(f) >> (b)) & 1)
#define set_bit(b,f) (*(f) |= 1ul << (b))
#define clear_bit(b,f) (*(f) &= ~(1ul << (b)))
#define clear_and_wake_up_bit clear_bit
static bool test_and_clear_bit(int b, unsigned long *f)
{
    bool v = test_bit(b,f);
    clear_bit(b,f);
    return v;
}
static int setup(struct ath11k_pdev *pdev)
{
    assert(pdev->ar == radio && radio->conf_mutex && halts == 1 && !wait_expired);
    assert(list_empty(&radio->arvifs) && radio->ab->recovery_start == 1);
    commands++;
    return start_err;
}
static void ieee80211_resume_disconnect(struct ieee80211_vif *v)
{
    assert(v && v == target && halts == 1 && list_empty(&radio->arvifs));
    resumes++;
}
static int wait_for_completion_timeout(int *v, int t)
{
    assert(v == &radio->ab->reconfigure_complete && t == 10*HZ);
    assert(radio->ab->recovery_start == 1 && halts == 1);
    waits++;
    return !wait_expired;
}
static int wait_on_bit_timeout(unsigned long *flags, int b, int task, int t);

/* CALLBACKS */

static int wait_on_bit_timeout(unsigned long *flags, int b, int task, int t)
{
    assert(test_bit(b,flags) && task == TASK_UNINTERRUPTIBLE && t == 5*HZ);
    assert(!radio->conf_mutex && radio->state == ATH11K_STATE_ON);
    if (worker_time) {
        radio->ab->is_reset = true;
        ath11k_core_post_reconfigure_recovery(radio->ab);
        assert(!test_bit(b,flags));
    }
    return worker_time == 1 ? 0 : -EAGAIN;
}

static void attach(struct ath11k *ar, struct ath11k_vif *arvif)
{
    /* RESET */
    /* INIT */
    /* ADD */
}

enum order { CLEAN, LEGACY, EARLY, NO_WORKER, LATE, NORMAL, BOUNDARY, FAIL_FW, FAIL_START };
static void replay(enum order order)
{
    struct ath11k_base ab = { .wifi_wow_active = order != LEGACY, .num_radios = 1,
        .reset_count = 1, .hw_params.support_fw_mac_sequence = true };
    struct ath11k ar = { .ab = &ab, .state = ATH11K_STATE_ON, .pdev = ab.pdevs };
    struct ath11k_vif vif;
    struct ieee80211_vif macvif = {0};
    struct ieee80211_sub_if_data sta = { .flags = 1, .vif.drv_priv = &vif };
    struct ieee80211_sub_if_data *sdata = &sta;
    struct ieee80211_local l = { .interfaces = sdata, .hw = { &ar, sizeof(vif) } };
    struct ieee80211_local *local = &l;
    ab.pdevs[0].ar = radio = &ar;
    offload = order == CLEAN ? 0 : -EAGAIN;
    worker_time = order == BOUNDARY ? 2 : order >= NORMAL;
    wait_expired = order == FAIL_FW;
    start_err = order == FAIL_START ? -EAGAIN : 0;
    halts = restarts = warns = bad_link = resumes = commands = waits = late = 0;
    INIT_LIST_HEAD(&ar.arvifs);
    attach(&ar, &vif);
    vif.vif = target = &macvif;
    assert(!bad_link);
    if (order == EARLY)
        ath11k_core_post_reconfigure_recovery(&ab);
    int rc = ath11k_wow_op_resume(&local->hw);
    assert(!ar.conf_mutex && !ab.wifi_wow_active);
    if (order == EARLY) {
        assert(!rc && halts == 1 && restarts == 1 && !ar.dev_flags && !resumes);
        return;
    }
    assert(!restarts);
    if (order == CLEAN || order == LEGACY) {
        assert(rc == (order == LEGACY) && !ar.dev_flags && ar.arvifs.next == &vif.list);
        assert(!resumes && !halts);
        return;
    }
    if (!worker_time) {
        assert(rc == -ETIMEDOUT && ar.state == ATH11K_STATE_ON && !ar.dev_flags);
        assert(!resumes && !halts && !commands && ar.arvifs.next == &vif.list);
        if (order == LATE) {
            ath11k_core_post_reconfigure_recovery(&ab);
            assert(halts == 1 && restarts == 1 && list_empty(&ar.arvifs));
        }
        return;
    }
    assert(rc == 1 && ar.state == ATH11K_STATE_RESTARTING && halts == 1 && resumes == 1);
    assert(test_bit(ATH11K_FLAG_WOW_RECONFIG,&ar.dev_flags));
    rc = ath11k_mac_op_start(&local->hw);
    assert(waits == 1 && !ar.conf_mutex && commands == !wait_expired);
    assert(rc == (wait_expired ? -ETIMEDOUT : start_err));
    if (rc) {
        assert(ar.state == ATH11K_STATE_OFF && !ar.dev_flags);
        ieee80211_handle_reconfig_failure(local);
        assert(!sta.flags && local->reconfig_failure);
        drv_remove_interface(local, sdata);
        /* CLEAR */
    }
    attach(&ar, &vif);
    assert(!bad_link && vif.list.prev == &ar.arvifs && vif.list.next == &ar.arvifs);
    if (!rc) {
        vif.is_up = true;
        vif.vdev_type = WMI_VDEV_TYPE_STA;
        ath11k_mac_op_reconfig_complete(&local->hw, IEEE80211_RECONFIG_TYPE_RESTART);
        assert(!late && ar.state == ATH11K_STATE_ON && !ab.is_reset && ab.reset_complete == 1);
    }
    assert(!ar.dev_flags && !ar.conf_mutex && !restarts && halts == 1);
    radio = NULL;
}
int main(void)
{
    for (int i = CLEAN; i <= FAIL_START; ++i)
        replay(i);
    puts("PASS clean, legacy, early worker, absent worker, late worker");
    puts("PASS synchronous recovery and timeout-boundary takeover");
    puts("PASS firmware timeout and failed start both allow clean vif reuse");
}

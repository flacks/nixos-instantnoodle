/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* Host fixture for the opt-in station suspend and resume callbacks. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
enum { ATH11K_STATE_ON, ATH11K_STATE_OFF, ATH11K_STATE_RESTARTING,
       ATH11K_STATE_RESTARTED, ATH11K_STATE_WEDGED, ATH11K_STATE_FTM };
enum { WMI_VDEV_TYPE_STA = 1 };
struct ath11k_vif { bool is_up; int vdev_type; };
struct cfg80211_wowlan {
    bool magic_pkt, disconnect, any, gtk_rekey_failure, eap_identity_req,
         four_way_handshake, rfkill_release, n_patterns, tcp, nd_config;
};
struct device { struct { bool wakeirq; } power; };
struct ath11k_base { struct device *dev; bool wifi_wow_active, wifi_wow_blocked; };
struct ath11k {
    struct ath11k_base *ab;
    int conf_mutex, state;
    struct { struct ath11k_vif vif; int count; } arvifs;
};
struct ieee80211_hw { struct ath11k *priv; };
static int failure, step, irq, ce, restarts, wakes, resumes;
static bool strict = true;
static int op(void) { return ++step == failure ? -EIO : 0; }
#define list_is_singular(v) ((v)->count == 1)
#define list_first_entry(v, type, member) (&(v)->vif)
#define WRITE_ONCE(v,x) ((v) = (x))
#define dev_warn(...) ((void)0)
#define ath11k_warn(...) ((void)0)
#define mutex_lock(m) assert(++*(m) == 1)
#define mutex_unlock(m) assert(--*(m) == 0)
#define ath11k_strict_s2idle(ab) strict
#define ath11k_mac_wait_tx_complete(a) op()
#define ath11k_dp_rx_pktlog_stop(a,b) op()
#define ath11k_wow_cleanup(a) op()
#define ath11k_wow_set_wakeups(a,b) op()
#define ath11k_wow_protocol_offload(a,b) op()
#define ath11k_wow_set_hw_filter(a) op()
#define ath11k_wow_set_keepalive(a,b,c) op()
#define ath11k_wow_enable(a) op()
#define ath11k_ce_stop_shadow_timers(a) ((void)0)
#define ath11k_dp_stop_shadow_timers(a) ((void)0)
#define ath11k_hif_irq_disable(a) assert(--irq == 0)
#define ath11k_hif_ce_irq_disable(a) assert(--ce == 0)
#define ath11k_hif_irq_enable(a) assert(++irq == 1)
#define ath11k_hif_ce_irq_enable(a) assert(++ce == 1)
#define ath11k_hif_suspend(a) op()
#define ath11k_hif_resume(a) (resumes++,op())
#define ath11k_wow_wakeup(a) (wakes++,op())
#define ath11k_wow_clear_hw_filter(a) op()
#define ath11k_wow_nlo_cleanup(a) op()
#define ath11k_dp_rx_pktlog_start(a) (restarts++,op())

/* ACTUAL FUNCTIONS */

int main(void)
{
    struct device dev = { .power.wakeirq = true };
    struct ath11k_base ab = { .dev = &dev };
    struct ath11k ar = { .ab = &ab, .state = ATH11K_STATE_ON,
        .arvifs = { .count = 1, .vif = {true, WMI_VDEV_TYPE_STA} } };
    struct ieee80211_hw hw = { .priv = &ar };
    struct cfg80211_wowlan w = { .magic_pkt = true };

    assert(!ath11k_wifi_wow_admit(&ar, NULL));
    assert(!ath11k_wifi_wow_admit(&ar, &w));
    wake_enabled = true;
    assert(ath11k_wifi_wow_admit(&ar, &w));
    bool *forbidden[] = { &w.disconnect, &w.any, &w.gtk_rekey_failure,
        &w.eap_identity_req, &w.four_way_handshake, &w.rfkill_release,
        &w.n_patterns, &w.tcp, &w.nd_config, &ab.wifi_wow_active,
        &ab.wifi_wow_blocked, &dev.power.wakeirq, &ar.arvifs.vif.is_up, &w.magic_pkt };
    for (unsigned i = 0; i < sizeof(forbidden)/sizeof(*forbidden); i++) {
        bool *flag = forbidden[i];
        *flag = !*flag;
        assert(ath11k_wow_op_suspend(&hw, &w) == -EBUSY);
        assert(!ar.conf_mutex);
        *flag = !*flag;
    }
    ar.arvifs.count = 2;
    assert(!ath11k_wifi_wow_admit(&ar, &w));
    ar.arvifs.count = 1;
    ar.arvifs.vif.vdev_type = 2;
    assert(!ath11k_wifi_wow_admit(&ar, &w));
    ar.arvifs.vif.vdev_type = WMI_VDEV_TYPE_STA;
    for (failure = 1; failure <= 10; failure++) {
        step = restarts = wakes = 0;
        irq = ce = 1;
        assert(ath11k_wow_op_suspend(&hw, &w) != 0);
        assert(irq && ce && !ab.wifi_wow_active && !ar.conf_mutex);
        assert(restarts == (failure != 1) && wakes == (failure >= 9));
    }
    step = failure = 0;
    assert(!ath11k_wow_op_suspend(&hw, &w) && step == 10);
    assert(ab.wifi_wow_active && !irq && !ce);
    ab.wifi_wow_blocked = true;
    assert(ath11k_wow_op_resume(&hw) == -EIO && !resumes && !ar.conf_mutex);
    ab.wifi_wow_blocked = false;
    assert(!ath11k_wow_op_resume(&hw) && resumes == 1);
    assert(irq && ce && !ab.wifi_wow_active && !ar.conf_mutex);
    strict = false;
    assert(!ath11k_wow_op_suspend(&hw, &w) && !ab.wifi_wow_active);
    assert(!ath11k_wow_op_resume(&hw));
    puts("PASS: station admission, 10 preparation faults, PCI guard, resume and non-strict path");
}

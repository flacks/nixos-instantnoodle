/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* Jean Lucas <jean@4ray.co>. Host fixture, not a kernel/hardware simulation. */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

#define __maybe_unused __attribute__((unused))
#define ATH11K_DBG_BOOT 0
#define ath11k_dbg(...) ((void)0)
#define ath11k_warn(...) ((void)0)
#define PCI_VENDOR_ID_QCOM 0x17cb
#define QCA6390_DEVICE_ID 0x1101
#define ATH11K_FLAG_QMI_FAIL 0
#define ATH11K_MON_TIMER_INTERVAL 10
#define ATH11K_RESET_TIMEOUT_HZ 100
#define PM_SUSPEND_ON 0
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define ATH11K_STATE_OFF 0
#define ATH11K_STATE_ON 1
#define ATH11K_PM_DEFAULT 0
#define ATH11K_PM_WOW 1
#define PCI_D0 0
#define PCI_VENDOR_ID 0
#define PCI_COMMAND 4
#define PCI_COMMAND_MEMORY 2
#define PCI_COMMAND_MASTER 4
typedef uint32_t u32;
typedef uint16_t u16;
static int pm_suspend_target_state __maybe_unused;
static unsigned assertions;
#define CHECK(expr, want) do { \
    long got_ = (long)(expr), want_ = (long)(want); \
    assertions++; \
    if (got_ != want_) { \
        fprintf(stderr, "%s:%d: %s: got %ld, expected %ld\n", \
                __FILE__, __LINE__, #expr, got_, want_); exit(1); \
    } \
} while (0)

struct timer_list { bool pending; unsigned starts, stops; };
struct completion { unsigned done; };
struct ath11k { int state; char alpha2[2]; };
struct ath11k_pci;
struct ath11k_base {
    bool strict_s2idle;
    unsigned long dev_flags;
    struct { bool supports_suspend, current_cc_support; } hw_params;
    struct { struct ath11k *ar; } pdevs[1];
    int actual_pm_policy;
    struct completion restart_completed;
    struct timer_list mon_reap_timer;
    struct ath11k_pci *pci;
};
struct device { struct ath11k_base *data; void *of_node; };
struct pci_dev;
struct pci_bus { int number, domain; struct pci_bus *parent; struct pci_dev *self; };
struct pci_dev { unsigned vendor, device, devfn; int current_state; struct pci_bus *bus; struct device dev; };
struct ath11k_pci { struct pci_dev *pdev; int resume_error; };
static __maybe_unused struct ath11k_pci *ath11k_pci_priv(struct ath11k_base *ab) { return ab->pci; }
static int __maybe_unused pci_read_config_dword(struct pci_dev *pdev, int where, u32 *value)
{ CHECK(where, PCI_VENDOR_ID); *value = (u32)pdev->device << 16 | pdev->vendor; return 0; }
static int __maybe_unused pci_read_config_word(struct pci_dev *pdev, int where, u16 *value)
{ (void)pdev; CHECK(where, PCI_COMMAND); *value = PCI_COMMAND_MEMORY | PCI_COMMAND_MASTER; return 0; }
static bool machine __maybe_unused, property __maybe_unused;
static int __maybe_unused pci_domain_nr(struct pci_bus *b) { return b->domain; }
static bool __maybe_unused pci_is_root_bus(struct pci_bus *b) { return !b->parent; }
static __maybe_unused struct pci_dev *pci_upstream_bridge(struct pci_dev *p) { return p->bus->self; }
static bool __maybe_unused of_machine_is_compatible(const char *s)
{ CHECK(strcmp(s, "oneplus,instantnoodle"), 0); return machine; }
static bool __maybe_unused of_property_read_bool(void *node, const char *s)
{ CHECK(strcmp(s, "oneplus,strict-s2idle-suspend"), 0); return node && property; }
static __maybe_unused struct ath11k_base *dev_get_drvdata(struct device *d) { return d->data; }
static bool __maybe_unused test_bit(int bit, const unsigned long *value) { return (*value >> bit) & 1; }

#ifdef LAYER_PCI
static int suspend_result, late_result, resume_result, early_result;
static unsigned suspend_calls, late_calls, resume_calls, early_calls;
static int ath11k_core_suspend(struct ath11k_base *ab) { (void)ab; suspend_calls++; return suspend_result; }
static int ath11k_core_suspend_late(struct ath11k_base *ab) { (void)ab; late_calls++; return late_result; }
static int ath11k_core_resume(struct ath11k_base *ab) { (void)ab; resume_calls++; return resume_result; }
static int ath11k_core_resume_early(struct ath11k_base *ab) { (void)ab; early_calls++; return early_result; }
#else
static unsigned purge_calls, tx_calls, ce_stops, dp_stops, irq_stops, ce_irq_stops;
static unsigned power_down_calls, power_up_calls, wow_calls;
static unsigned fail_purge;
static int purge_error, tx_error, power_up_error;
static unsigned long jiffies = 100;
static unsigned long msecs_to_jiffies(unsigned long ms) { return ms; }
static void mod_timer(struct timer_list *timer, unsigned long expires)
{
    CHECK(expires, jiffies + ATH11K_MON_TIMER_INTERVAL);
    timer->pending = true; timer->starts++;
}
static void timer_delete_sync(struct timer_list *timer)
{ timer->pending = false; timer->stops++; }
static int ath11k_dp_purge_mon_ring(struct ath11k_base *ab)
{ (void)ab; return ++purge_calls == fail_purge ? purge_error : 0; }
static int ath11k_mac_wait_tx_complete(struct ath11k *ar)
{ CHECK(ar != NULL, true); tx_calls++; return tx_error; }
static void ath11k_ce_stop_shadow_timers(struct ath11k_base *ab) { (void)ab; ce_stops++; }
static void ath11k_dp_stop_shadow_timers(struct ath11k_base *ab) { (void)ab; dp_stops++; }
static void ath11k_hif_irq_disable(struct ath11k_base *ab) { (void)ab; irq_stops++; }
static void ath11k_hif_ce_irq_disable(struct ath11k_base *ab) { (void)ab; ce_irq_stops++; }
static void ath11k_hif_power_down(struct ath11k_base *ab, bool suspend)
{ (void)ab; CHECK(suspend, true); power_down_calls++; }
static int ath11k_hif_power_up(struct ath11k_base *ab)
{ (void)ab; power_up_calls++; return power_up_error; }
static int ath11k_core_suspend_wow(struct ath11k_base *ab) { (void)ab; wow_calls++; return 0; }
static int ath11k_core_resume_wow(struct ath11k_base *ab) { (void)ab; wow_calls++; return 0; }
static int ath11k_reg_set_cc(struct ath11k *ar) { (void)ar; return 0; }
static void complete(struct completion *c) { c->done++; }
static void reinit_completion(struct completion *c) { c->done = 0; }
static long wait_for_completion_timeout(struct completion *c, unsigned timeout)
{ CHECK(timeout, ATH11K_RESET_TIMEOUT_HZ); return c->done; }

static struct ath11k radio;
static struct ath11k_base reset_core(bool strict, int target)
{
    pm_suspend_target_state = target;
    purge_calls = tx_calls = ce_stops = dp_stops = irq_stops = ce_irq_stops = 0;
    power_down_calls = power_up_calls = wow_calls = fail_purge = 0;
    purge_error = tx_error = power_up_error = 0;
    radio.state = ATH11K_STATE_OFF;
    return (struct ath11k_base){.strict_s2idle = strict,
        .hw_params = {.supports_suspend = true}, .pdevs = {{.ar = &radio}},
        .mon_reap_timer = {.pending = true}};
}

static void check_no_late_work(void)
{
    CHECK(irq_stops, 0); CHECK(ce_irq_stops, 0);
    CHECK(power_down_calls, 0); CHECK(power_up_calls, 0);
}
#endif

/* ACTUAL FUNCTIONS */

#ifdef LAYER_PCI
static void test_pci(void)
{
    struct pci_dev endpoint = {.vendor = PCI_VENDOR_ID_QCOM,
        .device = QCA6390_DEVICE_ID, .current_state = PCI_D0};
    struct ath11k_pci pci = {.pdev = &endpoint};
    struct ath11k_base ab = {.strict_s2idle = true, .pci = &pci};
    struct device dev = {.data = &ab};
    pm_suspend_target_state = PM_SUSPEND_TO_IDLE;
    suspend_result = -EIO;
    CHECK(ath11k_pci_pm_suspend(&dev), -EIO); /* Regression: old code returns 0. */
    CHECK(suspend_calls, 1);
    const int targets[] = {PM_SUSPEND_ON, PM_SUSPEND_TO_IDLE, PM_SUSPEND_MEM};
    const int errors[] = {0, -EIO, -ETIMEDOUT, -EOPNOTSUPP, -EBUSY};
    for (unsigned strict = 0; strict < 2; strict++) {
        ab.strict_s2idle = strict;
        for (unsigned t = 0; t < sizeof(targets)/sizeof(targets[0]); t++) {
            pm_suspend_target_state = targets[t];
            bool selected = strict && targets[t] == PM_SUSPEND_TO_IDLE;
            for (unsigned e = 0; e < sizeof(errors)/sizeof(errors[0]); e++) {
                /* Each matrix row models a fresh device, not a retry. */
                pci.resume_error = 0;
                suspend_result = late_result = errors[e];
                CHECK(ath11k_pci_pm_suspend(&dev), selected ? errors[e] : 0);
                CHECK(ath11k_pci_pm_suspend_late(&dev), selected ? errors[e] : 0);
                resume_result = early_result = errors[e];
                CHECK(ath11k_pci_pm_resume(&dev), errors[e]);
                CHECK(ath11k_pci_pm_resume_early(&dev), errors[e]);
            }
            unsigned before = suspend_calls;
            pci.resume_error = 0;
            ab.dev_flags = 1;
            CHECK(ath11k_pci_pm_suspend(&dev), selected ? -EBUSY : 0);
            CHECK(suspend_calls, before);
            CHECK(ath11k_pci_pm_resume(&dev), 0);
            ab.dev_flags = 0;
        }
    }
    /* A regular-suspend failure cannot leave a sticky policy on S2RAM. */
    pci.resume_error = 0;
    ab.strict_s2idle = true;
    suspend_result = -EIO;
    pm_suspend_target_state = PM_SUSPEND_TO_IDLE;
    CHECK(ath11k_pci_pm_suspend(&dev), -EIO);
    pm_suspend_target_state = PM_SUSPEND_MEM;
    CHECK(ath11k_pci_pm_suspend(&dev), 0);
}

#ifdef HAVE_MATCH
static void test_match(void)
{
    struct pci_bus root_bus = {0}, child = {.number = 1, .parent = &root_bus};
    struct pci_dev root = {.bus = &root_bus};
    struct pci_dev ep = {.vendor = PCI_VENDOR_ID_QCOM, .device = QCA6390_DEVICE_ID,
                         .bus = &child, .dev = {.of_node = &root_bus}};
    child.self = &root;
    machine = property = true;
    CHECK(ath11k_pci_strict_s2idle_match(&ep), true);
    machine = false; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); machine = true;
    property = false; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); property = true;
    ep.dev.of_node = NULL; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); ep.dev.of_node = &root_bus;
    ep.vendor++; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); ep.vendor--;
    ep.device++; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); ep.device--;
    child.domain = 2; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); child.domain = 0;
    child.number = 2; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); child.number = 1;
    ep.devfn = 1; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); ep.devfn = 0;
    child.self = NULL; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); child.self = &root;
    root.devfn = 1; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); root.devfn = 0;
    root_bus.number = 1; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); root_bus.number = 0;
    root_bus.parent = &child; CHECK(ath11k_pci_strict_s2idle_match(&ep), false); root_bus.parent = NULL;
}
#endif
#endif

#ifdef LAYER_CORE
static void test_core(void)
{
    struct ath11k_base ab = reset_core(true, PM_SUSPEND_TO_IDLE);
    ab.pdevs[0].ar = NULL;
    CHECK(ath11k_core_suspend(&ab), -EBUSY); /* Regression: skipped preparation. */
    CHECK(ab.mon_reap_timer.starts, 0); CHECK(purge_calls, 0);
    CHECK(ath11k_core_suspend_late(&ab), -EBUSY);
    check_no_late_work();

    const int targets[] = {PM_SUSPEND_ON, PM_SUSPEND_TO_IDLE, PM_SUSPEND_MEM};
    const int policies[] = {ATH11K_PM_DEFAULT, ATH11K_PM_WOW, 99};
    for (unsigned strict = 0; strict < 2; strict++) {
        for (unsigned t = 0; t < sizeof(targets)/sizeof(targets[0]); t++) {
            bool selected = strict && targets[t] == PM_SUSPEND_TO_IDLE;
            for (unsigned supported = 0; supported < 2; supported++) {
                for (unsigned state = 0; state < 3; state++) {
                    for (unsigned p = 0; p < sizeof(policies)/sizeof(policies[0]); p++) {
                        ab = reset_core(strict, targets[t]);
                        ab.hw_params.supports_suspend = supported;
                        ab.pdevs[0].ar = state ? &radio : NULL;
                        radio.state = state == 1 ? ATH11K_STATE_OFF : ATH11K_STATE_ON;
                        ab.actual_pm_policy = policies[p];
                        bool admitted = supported && state == 1;
                        int expected = !supported ? -EOPNOTSUPP :
                            !admitted ? (selected ? -EBUSY : 0) :
                            selected && policies[p] != ATH11K_PM_DEFAULT ? -EOPNOTSUPP : 0;
                        CHECK(ath11k_core_suspend(&ab), expected);
                        bool prepared = admitted && !expected && policies[p] != ATH11K_PM_WOW;
                        CHECK(purge_calls, prepared ? 2 : 0);
                        CHECK(tx_calls, prepared ? 1 : 0);
                        CHECK(ab.mon_reap_timer.pending, !prepared);
                        CHECK(ab.mon_reap_timer.starts, 0);
                        CHECK(ab.mon_reap_timer.stops, prepared ? 1 : 0);
                        CHECK(ce_stops, prepared ? 1 : 0); CHECK(dp_stops, prepared ? 1 : 0);
                        CHECK(ab.restart_completed.done, prepared ? 1 : 0);
                        CHECK(wow_calls, admitted && !expected && policies[p] == ATH11K_PM_WOW ? 1 : 0);
                        check_no_late_work();
                        CHECK(ath11k_core_suspend_late(&ab), expected);
                        CHECK(irq_stops, prepared ? 1 : 0); CHECK(ce_irq_stops, prepared ? 1 : 0);
                        CHECK(power_down_calls, prepared ? 1 : 0);
                        CHECK(ab.mon_reap_timer.starts, 0);
                        /* Early resume retains its old admission and errors. */
                        power_up_error = -EIO;
                        CHECK(ath11k_core_resume_early(&ab), !supported ? -EOPNOTSUPP :
                              admitted && policies[p] != ATH11K_PM_WOW ? -EIO : 0);
                        CHECK(power_up_calls, admitted && policies[p] != ATH11K_PM_WOW ? 1 : 0);
                    }
                }
            }
            /* Each returned preparation failure locally restores the monitor timer. */
            for (unsigned stage = 0; stage < 3; stage++) {
                ab = reset_core(strict, targets[t]);
                int error = stage == 0 ? -ENOBUFS : stage == 1 ? -ETIMEDOUT : -EIO;
                if (stage == 1) tx_error = error;
                else { fail_purge = stage == 0 ? 1 : 2; purge_error = error; }
                CHECK(ath11k_core_suspend(&ab), error);
                CHECK(ab.mon_reap_timer.pending, selected);
                CHECK(ab.mon_reap_timer.starts, selected ? 1 : 0);
                CHECK(ab.mon_reap_timer.stops, 1);
                CHECK(purge_calls, stage == 2 ? 2 : 1);
                CHECK(tx_calls, stage == 0 ? 0 : 1);
                CHECK(ce_stops, 0); CHECK(dp_stops, 0);
                CHECK(ab.restart_completed.done, 0);
                check_no_late_work();
                /* The failed attempt cannot poison the next default preparation. */
                fail_purge = 0; tx_error = 0;
                CHECK(ath11k_core_suspend(&ab), 0);
                CHECK(ab.restart_completed.done, 1);
                CHECK(ab.mon_reap_timer.pending, false);
                CHECK(ce_stops, 1); CHECK(dp_stops, 1);
            }
        }
    }
    /* Aborting before late suspend keeps restart completion signalled. */
    ab = reset_core(true, PM_SUSPEND_TO_IDLE);
    CHECK(ath11k_core_suspend(&ab), 0);
    CHECK(ab.restart_completed.done, 1); check_no_late_work();
    CHECK(ath11k_core_resume(&ab), 0);
    CHECK(ab.mon_reap_timer.pending, true);
    CHECK(ab.mon_reap_timer.starts, 1);
    /* Successful late suspend still pairs with early power-up/reset completion. */
    ab = reset_core(true, PM_SUSPEND_TO_IDLE);
    CHECK(ath11k_core_suspend(&ab), 0);
    CHECK(ath11k_core_suspend_late(&ab), 0);
    CHECK(ath11k_core_resume_early(&ab), 0);
    CHECK(ab.restart_completed.done, 0);
    CHECK(power_down_calls, 1); CHECK(power_up_calls, 1);
    CHECK(ath11k_core_resume(&ab), -ETIMEDOUT);
    CHECK(ab.mon_reap_timer.pending, false);
    complete(&ab.restart_completed); /* Firmware restart completion is mocked. */
    CHECK(ath11k_core_resume(&ab), 0);
    CHECK(ab.mon_reap_timer.pending, true);
}
#endif

int main(void)
{
#ifdef LAYER_PCI
    test_pci();
#ifdef HAVE_MATCH
    test_match();
#endif
    printf("PASS PCI: %u assertions; actual callbacks, mocked core/hardware\n", assertions);
#else
    test_core();
    printf("PASS core: %u assertions; actual preparation and timer helpers, mocked hardware\n", assertions);
#endif
    return 0;
}

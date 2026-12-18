/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* Host-side fixture. Only the PCI and Wi-Fi control flow is under test. */
#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <stdint.h>
typedef uint16_t u16;
typedef int pci_power_t;
#define __maybe_unused
#define PCI_D0 0
#define PCI_UNKNOWN 5
#define PCI_PM_CTRL 4
#define PCI_PM_CTRL_STATE_MASK 3
#define PCI_PM_CTRL_PME_ENABLE 0x100
#define PCI_CLASS_SERIAL_USB_EHCI 0xc0320
#define PCI_COMMAND 4
struct device;
struct dev_pm_ops { int (*suspend_noirq)(struct device *); int (*resume)(struct device *); };
struct driver { const struct dev_pm_ops *pm; };
struct device { struct driver *driver; struct {bool may_skip_resume;} power; };
struct pci_bus { struct pci_dev *self; };
struct pci_dev {
    struct device dev;
    bool state_saved, wakeup_prepared, skip_bus_pm;
    int current_state, pm_cap, class;
    struct pci_bus *bus;
};
struct ath11k_pci { struct pci_dev *pdev; };
struct ath11k_base { bool wifi_wow_active; };
static struct pci_dev ep, root;
static struct ath11k_pci ap={&ep};
static struct ath11k_base fixture_ab;
static bool strict, wake, capable;
static int fault, checks, saves, enables, disables, reads, sleeps;
static u16 pmcsr;
#define to_pci_dev(d) ((struct pci_dev *)(d))
#define dev_get_drvdata(d) ((void)(d), &fixture_ab)
#define ath11k_pci_priv(a) (&ap)
#define ath11k_strict_s2idle(a) strict
#define device_may_wakeup(d) wake
#define dev_info(...) ((void)0)
#define pci_dbg(...) ((void)0)
#define pci_WARN_ONCE(dev,cond,...) assert(!(cond))
#define pci_pm_set_unknown_state(p) ((p)->current_state=PCI_UNKNOWN)
#define dev_pm_skip_suspend(d) false
#define pci_has_legacy_pm_support(d) false
#define pci_legacy_suspend_late(d) (-EINVAL)
#define pci_legacy_resume(d) (-EINVAL)
#define pci_power_manageable(d) true
#define pci_fixup_device(...) ((void)0)
#define pm_suspend_no_platform() true
#define device_can_wakeup(d) true
#define pci_write_config_word(...) assert(false)
#define suspend_report_result(...) ((void)0)
#define pci_resume_ptm(d) ((void)0)
#define pci_pm_reenable_device(d) assert(false)
#define pci_restore_standard_config(d) ((d)->state_saved=false)
static int ath11k_pci_wifi_wow_check(struct ath11k_pci *p,bool noirq) {
    assert(p==&ap && noirq && !enables && !saves); checks++;
    return wake && fixture_ab.wifi_wow_active && fault!=1 ? 0 : -EBUSY;
}
static bool pci_pme_capable(struct pci_dev *p, int state) {
    assert(p==&ep && !state); return capable;
}
static int pci_save_state(struct pci_dev *p) {
    if (p==&ep) saves++;
    p->state_saved=true; return fault==2?-ENOMEM:0;
}
static int pci_enable_wake(struct pci_dev *p,int state,bool enable) {
    assert(!state);
    if (enable) {
        assert(p==&ep && checks==1 && saves==1 && !enables && p->state_saved);
        enables++;
        if (fault==3) return -EINVAL;
    } else if (p->wakeup_prepared) disables++;
    p->wakeup_prepared=enable; return 0;
}
static int pci_read_config_word(struct pci_dev *p,int where,u16 *v) {
    assert(p==&ep && p->wakeup_prepared && where==0x44);
    reads++; if (fault==4) return 1;
    *v=pmcsr; return 0;
}
static void pci_prepare_to_sleep(struct pci_dev *p) {sleeps++; p->current_state=3;}
/* CALLBACKS */
static struct dev_pm_ops ops={.suspend_noirq=ath11k_pci_pm_suspend_noirq}, parent_ops;
static struct driver wifi={&ops}, bridge={&parent_ops};
static struct pci_bus child={&root}, host;
static void reset(void) {
    ep=(struct pci_dev){.dev.driver=&wifi,.pm_cap=0x40,.bus=&child};
    root=(struct pci_dev){.dev.driver=&bridge,.bus=&host};
    strict=wake=capable=fixture_ab.wifi_wow_active=true;
    fault=checks=saves=enables=disables=reads=sleeps=0;
    pmcsr=0x108;
}
int main(void) {
    for (int i=0; i<2; ++i) {
        reset(); if (i) pmcsr|=0x8000;
        assert(!pci_pm_suspend_noirq(&ep.dev) && !pci_pm_suspend_noirq(&root.dev));
        assert(ep.skip_bus_pm && root.skip_bus_pm && !ep.current_state && !root.current_state);
        assert(!sleeps && checks==1 && saves==1 && enables==1 && reads==1);
        assert(ep.wakeup_prepared && !disables && !pci_pm_resume(&ep.dev));
        assert(!ep.wakeup_prepared && !ep.state_saved && disables==1);
    }
    for (int i=1; i<=7; ++i) {
        reset(); fault=i;
        if(i==5) pmcsr=0xffff;
        if(i==6) pmcsr=8;
        if(i==7) pmcsr=0x10b;
        assert(pci_pm_suspend_noirq(&ep.dev)==(i==1?-EBUSY:i==2?-ENOMEM:i==3?-EINVAL:-EIO));
        assert(!ep.wakeup_prepared && !root.skip_bus_pm && !sleeps);
        assert(enables==(i>=3) && reads==(i>=4) && disables==(i>=4));
        assert(!pci_pm_resume(&ep.dev) && !ep.state_saved);
    }
    for(int i=0;i<6;++i) {
        reset();
        switch(i) {
        case 0: capable=false; break;
        case 1: ep.current_state=3; break;
        case 2: ep.state_saved=true; break;
        case 3: ep.wakeup_prepared=true; break;
        case 4: wake=false; break;
        case 5: fixture_ab.wifi_wow_active=false; break;
        }
        assert(pci_pm_suspend_noirq(&ep.dev)==-EBUSY);
        assert(!saves && !enables && !reads && !sleeps);
    }
    for(int i=0;i<2;++i) {
        reset();
        if(i) strict=false;
        else wake=fixture_ab.wifi_wow_active=false;
        assert(!pci_pm_suspend_noirq(&ep.dev));
        assert(!checks && !enables && sleeps==1 && !root.skip_bus_pm);
    }
    puts("PASS real PCI and Wi-Fi callbacks, D0 and pending PME, restore and disarm, 13 failure and two bypass paths");
}

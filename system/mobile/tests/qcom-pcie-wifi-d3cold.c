#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define READ_ONCE(x) (x)
#define dev_err(...) ((void)0)
#define dev_dbg(...) ((void)0)
#define kBps_to_icc(x) (x)
#define PCI_VENDOR_ID_QCOM 0x17cb

struct device_driver { const char *name; };
struct device { void *data, *of_node; struct device_driver *driver; };
struct pci_host_bridge { int unused; };
struct pci_bus { struct pci_host_bridge *bridge; };
struct pci_dev { unsigned vendor, device; struct device dev; struct pci_bus *bus; };
struct dw_pcie;
struct dw_pcie_host_ops { void (*post_init)(void *); };
struct dw_pcie_rp {
    struct dw_pcie *pci; struct pci_host_bridge *bridge;
    const struct dw_pcie_host_ops *ops;
    bool msi_quiesced, cfg_quiesced;
};
struct dw_pcie { struct device *dev; unsigned long dbi_phys_addr; struct dw_pcie_rp pp; bool suspended; };
struct cfg { bool firmware_managed; };
struct qcom_pcie {
    struct dw_pcie *pci; struct cfg *cfg;
    bool suspended, fast_link_on_active, retained_owned, use_pm_opp;
    bool wifi_root_d3_test_active, wifi_d3cold_active;
    int wifi_d3cold_error;
    void *icc_mem, *icc_cpu;
};
static struct device dev;
static struct cfg cfg;
static struct qcom_pcie pcie;
static struct dw_pcie pci;
static struct pci_host_bridge bridge;
static struct pci_bus bus;
static struct pci_dev endpoint;
static struct device_driver driver = { "ath11k_pci" };
static bool machine, compatible, root_property, cold_property, strict_property;
static bool link_up, powered, endpoint_present;
static int pm_suspend_target_state, fail_at, legacy, endpoint_refs;
static char events[64];
static unsigned n_events;
static void event(char c) { assert(n_events < sizeof(events)-1); events[n_events++]=c; }
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool of_machine_is_compatible(const char *s) { assert(!strcmp(s,"oneplus,instantnoodle")); return machine; }
static bool of_device_is_compatible(void *n,const char *s) { (void)n; assert(!strcmp(s,"qcom,pcie-sm8250")); return compatible; }
static bool device_property_read_bool(struct device *d,const char *s) {
    if (d == &endpoint.dev) { assert(!strcmp(s,"oneplus,strict-s2idle-suspend")); return strict_property; }
    assert(d == &dev);
    if (!strcmp(s,"oneplus,wifi-root-d3-test")) return root_property;
    if (!strcmp(s,"oneplus,wifi-d3cold-test")) return cold_property;
    assert(!strcmp(s,"oneplus,modem-fast-link-on")); return true;
}
static struct pci_dev *pci_get_domain_bus_and_slot(int domain,int number,int devfn) {
    assert(domain==0 && number==1 && devfn==0);
    if (!endpoint_present) return NULL;
    endpoint_refs++; return &endpoint;
}
static struct pci_host_bridge *pci_find_host_bridge(struct pci_bus *b) { return b->bridge; }
static void pci_dev_put(struct pci_dev *p) { assert(p==&endpoint && endpoint_refs>0); endpoint_refs--; }
static int dw_pcie_msi_quiesce(struct dw_pcie_rp *p) {
    event('M'); if (fail_at==1) return -EIO;
    assert(powered && !p->msi_quiesced); p->msi_quiesced=true; return 0;
}
static int dw_pcie_config_quiesce(struct dw_pcie_rp *p) {
    event('C'); if (fail_at==2 || fail_at==8) return -EINVAL;
    assert(powered && p->msi_quiesced && !p->cfg_quiesced); p->cfg_quiesced=true; return 0;
}
static int dw_pcie_suspend_noirq_strict(struct dw_pcie *p) {
    event('S'); assert(powered && p->pp.msi_quiesced && p->pp.cfg_quiesced);
    if (fail_at==3 || fail_at==7) return -EBUSY;
    powered=false; p->suspended=true; return 0;
}
static int dw_pcie_resume_noirq_strict(struct dw_pcie *p) {
    event('R'); assert(!powered && p->suspended && p->pp.cfg_quiesced && p->pp.msi_quiesced);
    if (fail_at==4) return -ETIMEDOUT;
    powered=true; p->suspended=false; return 0;
}
static int dw_pcie_config_restore(struct dw_pcie_rp *p) {
    event('c'); assert(powered && p->cfg_quiesced);
    if (fail_at==5 || fail_at==7) return -EIO;
    p->cfg_quiesced=false; return 0;
}
static int dw_pcie_msi_restore(struct dw_pcie_rp *p) {
    event('m'); assert(powered && p->msi_quiesced && !p->cfg_quiesced);
    if (fail_at==6 || fail_at==8) return -EIO;
    p->msi_quiesced=false; return 0;
}
static void post_init(void *p) { assert(p==&pci.pp && powered && !pci.pp.cfg_quiesced && pci.pp.msi_quiesced); event('P'); }
static const struct dw_pcie_host_ops host_ops = { .post_init=post_init };
static bool dw_pcie_link_up(struct dw_pcie *p) { assert(p==&pci); legacy++; return link_up; }
static int icc_set_bw(void *p,int a,int b) { (void)p;(void)a;(void)b;legacy++; return 0; }
static int icc_disable(void *p) { (void)p;legacy++;return 0; }
static int icc_enable(void *p) { (void)p;legacy++;return 0; }
static void qcom_pcie_host_deinit(struct dw_pcie_rp *p) { (void)p;legacy++; }
static int qcom_pcie_host_init(struct dw_pcie_rp *p) { (void)p;legacy++;return 0; }
static int qcom_pcie_set_max_opp(struct device *p) { (void)p;legacy++;return 0; }
static void dev_pm_opp_set_opp(struct device *p,void *o) { (void)p;(void)o;legacy++; }
static void qcom_pcie_icc_opp_update(struct qcom_pcie *p) { (void)p;legacy++; }

/* ACTUAL FUNCTIONS */

static void reset(void) {
    dev=(struct device){0}; cfg=(struct cfg){0};
    pci=(struct dw_pcie){.dev=&dev,.dbi_phys_addr=0x60000000};
    pci.pp=(struct dw_pcie_rp){.pci=&pci,.bridge=&bridge,.ops=&host_ops};
    pcie=(struct qcom_pcie){.pci=&pci,.cfg=&cfg};dev.data=&pcie;
    bus.bridge=&bridge; endpoint=(struct pci_dev){.vendor=0x17cb,.device=0x1101,.dev.driver=&driver,.bus=&bus};
    machine=compatible=root_property=cold_property=strict_property=true;
    powered=link_up=endpoint_present=true;pm_suspend_target_state=PM_SUSPEND_TO_IDLE;
    fail_at=legacy=endpoint_refs=n_events=0;memset(events,0,sizeof(events));
}
int main(void) {
    /* These peers are unused by the pre-feature baseline, which must compile. */
    (void)pci_get_domain_bus_and_slot;(void)pci_find_host_bridge;(void)pci_dev_put;
    (void)dw_pcie_msi_quiesce;(void)dw_pcie_config_quiesce;(void)dw_pcie_config_restore;
    (void)dw_pcie_msi_restore;(void)dw_pcie_suspend_noirq_strict;(void)dw_pcie_resume_noirq_strict;
    for (int up=0;up<2;up++) {
        reset();link_up=up;
        assert(qcom_pcie_suspend_noirq(&dev)==0);
        assert(!powered && pci.suspended && pcie.wifi_d3cold_active);
        assert(!strcmp(events,"MCS") && !endpoint_refs && !legacy);
        assert(qcom_pcie_suspend_noirq(&dev)==-EBUSY);
        assert(qcom_pcie_resume_noirq(&dev)==0);
        assert(powered && !pci.suspended && !pcie.wifi_d3cold_active);
        assert(!pci.pp.cfg_quiesced && !pci.pp.msi_quiesced && !pcie.wifi_d3cold_error);
        assert(!strcmp(events,"MCSRcPm"));
    }
    for (int failure=1;failure<=3;failure++) {
        reset();fail_at=failure;
        int expected=failure==1 ? -EIO : failure==2 ? -EINVAL : -EBUSY;
        assert(qcom_pcie_suspend_noirq(&dev)==expected);
        assert(powered && !pci.suspended && !pcie.wifi_d3cold_active);
        assert(!pci.pp.cfg_quiesced && !pci.pp.msi_quiesced && !endpoint_refs);
        assert(!strcmp(events,failure==1 ? "M" : failure==2 ? "MCm" : "MCScm"));
    }
    for (int failure=4;failure<=6;failure++) {
        reset();assert(!qcom_pcie_suspend_noirq(&dev));fail_at=failure;
        assert(qcom_pcie_resume_noirq(&dev)<0 && pcie.wifi_d3cold_error<0);
        assert(pcie.wifi_d3cold_active && pci.pp.msi_quiesced);
        if (failure<=5) assert(pci.pp.cfg_quiesced);
        if (failure==4) assert(!powered && pci.suspended);
        unsigned count=n_events;
        pm_suspend_target_state=PM_SUSPEND_MEM;
        assert(qcom_pcie_suspend_noirq(&dev)==pcie.wifi_d3cold_error);
        assert(qcom_pcie_resume_noirq(&dev)==pcie.wifi_d3cold_error && n_events==count);
    }
    for (int failure=7;failure<=8;failure++) {
        reset();fail_at=failure;
        assert(qcom_pcie_suspend_noirq(&dev)<0 && pcie.wifi_d3cold_error==-EIO);
        assert(powered && !pci.suspended && pci.pp.msi_quiesced);
        assert(pci.pp.cfg_quiesced==(failure==7));
        unsigned count=n_events;
        assert(qcom_pcie_suspend_noirq(&dev)==-EIO);
        assert(qcom_pcie_resume_noirq(&dev)==-EIO && count==n_events);
    }
    for (int reason=0;reason<6;reason++) {
        reset();
        if (reason==0) strict_property=false;
        if (reason==1) endpoint_present=false;
        if (reason==2) endpoint.vendor=0x1234;
        if (reason==3) endpoint.device=0x1234;
        if (reason==4) endpoint.dev.driver=NULL;
        if (reason==5) endpoint.bus->bridge=NULL;
        assert(qcom_pcie_suspend_noirq(&dev)<0);
        assert(powered && !n_events && !endpoint_refs && !pci.pp.cfg_quiesced && !pci.pp.msi_quiesced);
    }
    reset();cold_property=false;
    assert(!qcom_pcie_suspend_noirq(&dev) && pcie.wifi_root_d3_test_active && !n_events && powered);
    assert(!qcom_pcie_resume_noirq(&dev));
    reset();pci.dbi_phys_addr=0x64000000;
    assert(!qcom_pcie_suspend_noirq(&dev) && pcie.fast_link_on_active && !n_events && powered);
    assert(!qcom_pcie_resume_noirq(&dev));
    reset();pm_suspend_target_state=PM_SUSPEND_MEM;
    assert(qcom_pcie_suspend_noirq(&dev)==-EOPNOTSUPP && !n_events && powered);
    reset();pcie.icc_mem=&cfg;
    assert(qcom_pcie_suspend_noirq(&dev)==-EOPNOTSUPP && !n_events && powered);
    reset();pcie.retained_owned=true;
    assert(qcom_pcie_suspend_noirq(&dev)==-EBUSY && !n_events && powered);
    assert(qcom_pcie_resume_noirq(&dev)==-EBUSY);
    reset();cfg.firmware_managed=true;
    assert(!qcom_pcie_suspend_noirq(&dev) && !qcom_pcie_resume_noirq(&dev) && !n_events);
    puts("PASS: normal Wi-Fi sleep pairing, abort, failure containment and modem exclusion");
}

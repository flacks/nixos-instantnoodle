#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
#define kBps_to_icc(x) (x)
struct device { void *data, *of_node; };
struct dw_pcie_rp { int unused; };
struct dw_pcie { struct device *dev; unsigned long dbi_phys_addr; struct dw_pcie_rp pp; };
struct cfg { bool firmware_managed; };
struct qcom_pcie {
    struct dw_pcie *pci; struct cfg *cfg;
    bool suspended, fast_link_on_active, use_pm_opp;
    void *icc_cpu, *icc_mem;
};
static struct device dev;
static struct cfg cfg;
static struct dw_pcie pci;
static struct qcom_pcie pcie;
static bool machine, compatible, property, link;
static int pm_suspend_target_state, disables, enables, inits, deinits, updates, snapshots;
static void *dev_get_drvdata(struct device *d) { return d->data; }
static bool of_machine_is_compatible(const char *s) { assert(!strcmp(s,"oneplus,instantnoodle")); return machine; }
static bool of_device_is_compatible(void *n, const char *s) { (void)n; assert(!strcmp(s,"qcom,pcie-sm8250")); return compatible; }
static bool device_property_read_bool(struct device *d, const char *s) { assert(d==&dev && !strcmp(s,"oneplus,modem-fast-link-on")); return property; }
static bool dw_pcie_link_up(struct dw_pcie *p) { assert(p==&pci); return link; }
static int icc_set_bw(void *p, int a, int b) { (void)p; (void)a; (void)b; return 0; }
static int icc_disable(void *p) { (void)p; disables++; return 0; }
static int icc_enable(void *p) { (void)p; enables++; return 0; }
static void qcom_pcie_host_deinit(struct dw_pcie_rp *p) { (void)p; deinits++; }
static int qcom_pcie_host_init(struct dw_pcie_rp *p) { (void)p; inits++; return 0; }
static void qcom_pcie_icc_opp_update(struct qcom_pcie *p) { (void)p; updates++; }
static int qcom_pcie_set_max_opp(struct device *d) { (void)d; return 0; }
static void dev_pm_opp_set_opp(struct device *d, void *o) { (void)d; (void)o; }
/* OPTIONAL SNAPSHOT */
/* CALLBACKS */
static void reset(void) {
    dev=(struct device){0}; cfg=(struct cfg){0};
    pci=(struct dw_pcie){.dev=&dev, .dbi_phys_addr=0x64000000};
    pcie=(struct qcom_pcie){.pci=&pci,.cfg=&cfg,.icc_cpu=&cfg,.icc_mem=&cfg,.use_pm_opp=true};
    dev.data=&pcie;
    machine=compatible=property=link=true;
    pm_suspend_target_state=PM_SUSPEND_TO_IDLE;
    disables=enables=inits=deinits=updates=snapshots=0;
}
int main(void) {
    reset();
    for (int i=0; i<3; i++) {
        assert(qcom_pcie_suspend_noirq(&dev)==0);
        assert(pcie.fast_link_on_active);
        assert(qcom_pcie_resume_noirq(&dev)==0);
        assert(!pcie.fast_link_on_active);
    }
    assert(!disables && !enables && !inits && !deinits && !updates && !snapshots);
    reset(); assert(!qcom_pcie_suspend_noirq(&dev)); property=false;
    assert(!qcom_pcie_resume_noirq(&dev)); assert(!enables && !updates);
    reset(); link=false; assert(qcom_pcie_suspend_noirq(&dev)==-ENOLINK);
    assert(!pcie.fast_link_on_active && !disables && !deinits);
    for (int reason=0; reason<5; reason++) {
        reset();
        switch (reason) {
        case 0: machine=false; break;
        case 1: compatible=false; break;
        case 2: property=false; break;
        case 3: pci.dbi_phys_addr=0x60000000; break;
        case 4: pm_suspend_target_state=PM_SUSPEND_MEM; break;
        }
        assert(!qcom_pcie_suspend_noirq(&dev));
        assert(!pcie.fast_link_on_active && disables==(reason==4 ? 0 : 1));
        assert(!qcom_pcie_resume_noirq(&dev));
        assert(enables==(reason==4 ? 0 : 1) && updates==1);
    }
    reset(); cfg.firmware_managed=true;
    assert(!qcom_pcie_suspend_noirq(&dev)); assert(!qcom_pcie_resume_noirq(&dev));
    assert(!pcie.fast_link_on_active && !disables && !enables);
    puts("PASS: root retention, paired resume, link failure and scope isolation");
    return 0;
}

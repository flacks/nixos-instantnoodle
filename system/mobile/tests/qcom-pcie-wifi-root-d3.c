#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stddef.h>

typedef uint32_t u32;
typedef uint16_t u16;
typedef uint8_t u8;
#define PCI_VENDOR_ID 0
#define PCI_VENDOR_ID_QCOM 0x17cb
#define PCI_CAP_ID_EXP 0x10
#define PCI_CAP_ID_MSIX 0x11
#define PCI_EXT_CAP_ID_DPC 0x1d
#define PCI_EXP_FLAGS 2
#define PCI_EXP_FLAGS_TYPE 0xf0
#define PCI_EXP_FLAGS_SLOT 0x100
#define PCI_EXP_TYPE_ENDPOINT 0
#define PCI_EXP_TYPE_ROOT_PORT 4
#define PCI_EXP_TYPE_UPSTREAM 5
#define PCI_EXP_TYPE_DOWNSTREAM 6
#define PCI_EXP_SLTCAP 0x14
#define PCI_EXP_SLTCAP_HPC (1U << 6)
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define READ_ONCE(v) (v)
#define IS_ENABLED(v) 0
#define CONFIG_X86 0
#define FIELD_GET(mask,v) (((v)&(mask)) >> 4)
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
#define kBps_to_icc(v) (v)
#define EPROBE_DEFER 517

struct device { void *data,*of_node; };
struct dw_pcie;
struct dw_pcie_rp { struct dw_pcie *pci; };
struct dw_pcie { struct device *dev; unsigned long dbi_phys_addr; struct dw_pcie_rp pp; };
struct qcom_pcie;
struct ops {
    int (*init)(struct qcom_pcie *);
    int (*post_init)(struct qcom_pcie *);
    int (*config_sid)(struct qcom_pcie *);
    void (*deinit)(struct qcom_pcie *);
};
struct cfg { bool firmware_managed; struct ops *ops; };
struct qcom_pcie {
    struct dw_pcie *pci; struct cfg *cfg;
    bool suspended,fast_link_on_active,use_pm_opp,retained_owned;
    bool wifi_root_d3_test_active;
    void *icc_mem,*icc_cpu;
};
struct pci_dev {
    bool is_hotplug_bridge,is_pciehp,is_thunderbolt;
    bool pcie;
    int type;
};
static struct device dev;
static struct dw_pcie pci;
static struct cfg cfg;
static struct qcom_pcie pcie;
static struct ops ops;
static u32 slot_cap,identity,post_slot_cap;
static u16 flags;
static bool machine,compatible,wifi_property,modem_property,link,read_only;
static bool sticky_hpc,corrupt_other_bits;
static int cap,pm_suspend_target_state;
static int reads,writes,ro_enable,ro_disable,phy_on,phy_off,create,on,off,destroy;
static int perst_asserts,perst_deasserts,core_init,core_deinit,host_deinit;
static int disables,enables,bandwidth,updates,opp,link_reads;
static bool pci_bridge_d3_disable,pci_bridge_d3_force;
static void *bridge_d3_blacklist;

static void *dev_get_drvdata(struct device *d) { return d->data; }
static struct dw_pcie *to_dw_pcie_from_pp(struct dw_pcie_rp *p) { return p->pci; }
static struct qcom_pcie *to_qcom_pcie(struct dw_pcie *p) { return p->dev->data; }
static bool of_machine_is_compatible(const char *s) { assert(!strcmp(s,"oneplus,instantnoodle"));return machine; }
static bool of_device_is_compatible(void *n,const char *s) { (void)n;assert(!strcmp(s,"qcom,pcie-sm8250"));return compatible; }
static bool device_property_read_bool(struct device *d,const char *s) {
    assert(d==&dev);
    if (!strcmp(s,"oneplus,wifi-root-d3-test")) return wifi_property;
    assert(!strcmp(s,"oneplus,modem-fast-link-on"));return modem_property;
}
static int dw_pcie_find_capability(struct dw_pcie *p,int id) { assert(p==&pci && id==PCI_CAP_ID_EXP);reads++;return cap; }
static u32 dw_pcie_readl_dbi(struct dw_pcie *p,int reg) { assert(p==&pci);reads++;return reg==PCI_VENDOR_ID ? identity : (assert(reg==cap+PCI_EXP_SLTCAP),slot_cap); }
static u16 dw_pcie_readw_dbi(struct dw_pcie *p,int reg) { assert(p==&pci && reg==cap+PCI_EXP_FLAGS);reads++;return flags; }
static void dw_pcie_dbi_ro_wr_en(struct dw_pcie *p) { assert(p==&pci && !read_only);read_only=true;ro_enable++; }
static void dw_pcie_dbi_ro_wr_dis(struct dw_pcie *p) { assert(p==&pci && read_only);read_only=false;ro_disable++; }
static void dw_pcie_writel_dbi(struct dw_pcie *p,int reg,u32 value) {
    assert(p==&pci && reg==cap+PCI_EXP_SLTCAP && read_only);writes++;
    slot_cap=value | (sticky_hpc ? PCI_EXP_SLTCAP_HPC : 0);
    if (corrupt_other_bits) slot_cap ^= 1;
}
static int op_init(struct qcom_pcie *p) { assert(p==&pcie);core_init++;return 0; }
static int op_post(struct qcom_pcie *p) { assert(p==&pcie);slot_cap=post_slot_cap;return 0; }
static void op_deinit(struct qcom_pcie *p) { assert(p==&pcie);core_deinit++; }
static void qcom_pcie_perst_assert(struct qcom_pcie *p) { assert(p==&pcie);perst_asserts++; }
static void qcom_pcie_perst_deassert(struct qcom_pcie *p) { assert(p==&pcie);perst_deasserts++; }
static int qcom_pcie_phy_power_on(struct qcom_pcie *p) { assert(p==&pcie);phy_on++;return 0; }
static void qcom_pcie_phy_power_off(struct qcom_pcie *p) { assert(p==&pcie);phy_off++; }
static int pci_pwrctrl_create_devices(struct device *d) { assert(d==&dev);create++;return 0; }
static int pci_pwrctrl_power_on_devices(struct device *d) { assert(d==&dev);on++;return 0; }
static void pci_pwrctrl_power_off_devices(struct device *d) { assert(d==&dev);off++; }
static void pci_pwrctrl_destroy_devices(struct device *d) { assert(d==&dev);destroy++; }
static void qcom_pcie_clear_aspm_l0s(struct dw_pcie *p) { assert(p==&pci); }
static void dw_pcie_remove_capability(struct dw_pcie *p,int id) { assert(p==&pci && id==PCI_CAP_ID_MSIX); }
static void dw_pcie_remove_ext_capability(struct dw_pcie *p,int id) { assert(p==&pci && id==PCI_EXT_CAP_ID_DPC); }
static bool dw_pcie_link_up(struct dw_pcie *p) { assert(p==&pci);link_reads++;return link; }
static int icc_set_bw(void *p,int a,int b) { (void)p;(void)a;(void)b;bandwidth++;return 0; }
static int icc_disable(void *p) { (void)p;disables++;return 0; }
static int icc_enable(void *p) { (void)p;enables++;return 0; }
static void qcom_pcie_host_deinit(struct dw_pcie_rp *p) { (void)p;host_deinit++; }
static void qcom_pcie_icc_opp_update(struct qcom_pcie *p) { (void)p;updates++; }
static int qcom_pcie_set_max_opp(struct device *d) { (void)d;opp++;return 0; }
static void dev_pm_opp_set_opp(struct device *d,void *o) { (void)d;(void)o;opp++; }
static bool pci_is_pcie(struct pci_dev *p) { return p->pcie; }
static int pci_pcie_type(struct pci_dev *p) { return p->type; }
static bool pciehp_is_native(struct pci_dev *p) { (void)p;return true; }
static bool platform_pci_bridge_d3(struct pci_dev *p) { (void)p;return false; }
static bool dmi_check_system(void *v) { (void)v;return false; }
static int dmi_get_bios_year(void) { return 2020; }
static void pcie_capability_read_dword(struct pci_dev *p,int reg,u32 *value) { (void)p;assert(reg==PCI_EXP_SLTCAP);*value=slot_cap; }

/* ACTUAL FUNCTIONS */

static void reset(void) {
    dev=(struct device){0};pci=(struct dw_pcie){.dev=&dev,.dbi_phys_addr=0x60000000};
    pci.pp.pci=&pci;ops=(struct ops){.init=op_init,.post_init=op_post,.deinit=op_deinit};
    cfg=(struct cfg){.ops=&ops};pcie=(struct qcom_pcie){.pci=&pci,.cfg=&cfg,.use_pm_opp=true,.icc_cpu=&cfg,.icc_mem=&cfg};dev.data=&pcie;
    machine=compatible=wifi_property=modem_property=link=true;
    sticky_hpc=corrupt_other_bits=read_only=false;slot_cap=post_slot_cap=0x6007f;identity=0x010b17cb;
    flags=(PCI_EXP_TYPE_ROOT_PORT<<4)|PCI_EXP_FLAGS_SLOT;cap=0x70;pm_suspend_target_state=PM_SUSPEND_TO_IDLE;
    reads=writes=ro_enable=ro_disable=phy_on=phy_off=create=on=off=destroy=0;
    perst_asserts=perst_deasserts=core_init=core_deinit=host_deinit=0;
    disables=enables=bandwidth=updates=opp=link_reads=0;
}
static bool admitted(void) {
    struct pci_dev root={.pcie=true,.type=PCI_EXP_TYPE_ROOT_PORT};
    set_pcie_hotplug_bridge(&root);
    return pci_bridge_d3_possible(&root);
}
int main(int argc,char **argv) {
    (void)dw_pcie_find_capability;(void)dw_pcie_readl_dbi;(void)dw_pcie_readw_dbi;
    (void)dw_pcie_dbi_ro_wr_en;(void)dw_pcie_dbi_ro_wr_dis;(void)dw_pcie_writel_dbi;
    (void)qcom_pcie_suspend_noirq;(void)qcom_pcie_resume_noirq;
    reset();assert(!admitted());
    assert(!qcom_pcie_host_init(&pci.pp));
    assert(admitted());
    if (argc>1 && !strcmp(argv[1],"admission")) return 0;
    assert(slot_cap==(0x6007f & ~PCI_EXP_SLTCAP_HPC));
    assert(writes==1 && ro_enable==1 && ro_disable==1 && !read_only);
    for (int reason=0;reason<4;reason++) {
        reset();
        switch (reason) {
        case 0:machine=false;break;
        case 1:compatible=false;break;
        case 2:wifi_property=false;break;
        case 3:pci.dbi_phys_addr=0x64000000;break;
        }
        assert(!qcom_pcie_host_init(&pci.pp));
        assert(!admitted() && slot_cap==0x6007f && !reads && !writes && !ro_enable);
    }
    reset();post_slot_cap &= ~PCI_EXP_SLTCAP_HPC;
    assert(!qcom_pcie_host_init(&pci.pp) && admitted() && !writes && !ro_enable);
    for (int reason=0;reason<7;reason++) {
        int expected=-EINVAL;
        reset();
        switch (reason) {
        case 0:identity=~0U;expected=-ENODEV;break;
        case 1:identity=0x030217cb;expected=-ENODEV;break;
        case 2:cap=0;break;
        case 3:flags=PCI_EXP_FLAGS_SLOT;break;
        case 4:flags=PCI_EXP_TYPE_ROOT_PORT<<4;break;
        case 5:flags=0xffff;break;
        case 6:post_slot_cap=~0U;expected=-EIO;break;
        }
        assert(qcom_pcie_host_init(&pci.pp)==expected);
        assert(!writes && !ro_enable && !read_only && !perst_deasserts);
        assert(off==1 && destroy==1 && phy_off==1 && core_deinit==1);
    }
    for (int corrupt=0;corrupt<2;corrupt++) {
        reset();sticky_hpc=!corrupt;corrupt_other_bits=corrupt;
        assert(qcom_pcie_host_init(&pci.pp)==-EIO);
        assert(writes==1 && ro_enable==1 && ro_disable==1 && !read_only);
        assert(off==1 && destroy==1 && phy_off==1 && core_deinit==1 && !perst_deasserts);
    }
    for (int state=0;state<2;state++) {
        reset();link=state;
        assert(!qcom_pcie_suspend_noirq(&dev));
        assert(!host_deinit && !disables && !bandwidth && !opp && !link_reads);
        assert(pcie.wifi_root_d3_test_active && !pcie.fast_link_on_active && !pcie.suspended);
        assert(qcom_pcie_suspend_noirq(&dev)==-EBUSY);
        pm_suspend_target_state=PM_SUSPEND_MEM;
        assert(!qcom_pcie_resume_noirq(&dev));
        assert(!pcie.wifi_root_d3_test_active && !pcie.fast_link_on_active);
        assert(!host_deinit && !disables && !enables && !bandwidth && !opp && !updates && !link_reads);
    }
    reset();pm_suspend_target_state=PM_SUSPEND_MEM;
    assert(qcom_pcie_suspend_noirq(&dev)==-EOPNOTSUPP);
    assert(!pcie.wifi_root_d3_test_active && !disables && !host_deinit && !link_reads);
    reset();pcie.retained_owned=true;
    assert(qcom_pcie_suspend_noirq(&dev)==-EBUSY && !pcie.wifi_root_d3_test_active);
    assert(qcom_pcie_resume_noirq(&dev)==-EBUSY);
    reset();cfg.firmware_managed=true;
    assert(!qcom_pcie_suspend_noirq(&dev) && !qcom_pcie_resume_noirq(&dev));
    assert(!pcie.wifi_root_d3_test_active && !disables && !link_reads);
    reset();pci.dbi_phys_addr=0x64000000;
    assert(!qcom_pcie_suspend_noirq(&dev) && pcie.fast_link_on_active);
    assert(!pcie.wifi_root_d3_test_active && link_reads==1 && !disables && !host_deinit);
    assert(!qcom_pcie_resume_noirq(&dev) && !pcie.fast_link_on_active && !enables && !updates);
    reset();pci.dbi_phys_addr=0x64000000;link=false;
    assert(qcom_pcie_suspend_noirq(&dev)==-ENOLINK);
    assert(!pcie.fast_link_on_active && !host_deinit && !disables);
    reset();wifi_property=false;link=false;
    assert(!qcom_pcie_suspend_noirq(&dev));
    assert(host_deinit==1 && disables==1 && bandwidth==1 && opp==1 && link_reads==1);
    assert(!pcie.wifi_root_d3_test_active && pcie.suspended);
    assert(!qcom_pcie_resume_noirq(&dev) && !pcie.suspended && enables==1 && updates==1);
    puts("PASS: root admission, scope, readback and noirq resource hold");
    return 0;
}

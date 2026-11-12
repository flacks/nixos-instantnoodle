#include <assert.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;
#define PCI_CAP_ID_EXP 0x10
#define PCI_EXP_LNKCTL 0x10
#define PCI_EXP_LNKCTL_ASPM_L1 2
#define PCIE_PME_TO_L2_TIMEOUT_US 10000
#define dev_warn(...) ((void)0)
#define dev_err(...) ((void)0)
#define read_poll_timeout(op,val,condition,delay,timeout,atomic,arg) \
    ((void)(delay),(void)(timeout),(void)(atomic),(val)=op(arg),(condition)?0:-ETIMEDOUT)
enum dw_pcie_ltssm { DW_PCIE_LTSSM_DETECT_WAIT=1, DW_PCIE_LTSSM_L0=0x11, DW_PCIE_LTSSM_L2_IDLE=0x15 };
struct dw_pcie;
struct pci_host_bridge { int unused; };
struct dw_pcie_rp;
struct dw_pcie_host_ops {
    void (*pme_turn_off)(struct dw_pcie_rp *);
    int (*init)(struct dw_pcie_rp *);
    void (*deinit)(struct dw_pcie_rp *);
    void (*post_init)(struct dw_pcie_rp *);
};
struct dw_pcie_ops { enum dw_pcie_ltssm (*get_ltssm)(struct dw_pcie *); };
struct dw_pcie_rp {
    const struct dw_pcie_host_ops *ops;
    struct pci_host_bridge *bridge;
    bool msi_quiesced,cfg_quiesced,skip_l23_ready;
};
struct dw_pcie { void *dev; struct dw_pcie_rp pp; const struct dw_pcie_ops *ops; bool suspended; };
static struct dw_pcie pci;
static struct dw_pcie_host_ops host_ops;
static struct dw_pcie_ops ops;
static struct pci_host_bridge bridge;
static bool link, eligible, pme_capable, aspm_l1, powered;
static enum dw_pcie_ltssm ltssm;
static int fail_at, checks, post_calls;
static char events[64];static unsigned n_events;
static void event(char c) { assert(n_events<sizeof(events)-1);events[n_events++]=c; }
static bool dw_pcie_link_up(struct dw_pcie *p) { assert(p==&pci && powered);return link; }
static int dw_pcie_find_capability(struct dw_pcie *p,int id) { assert(p==&pci && id==PCI_CAP_ID_EXP);return 0x70; }
static u16 dw_pcie_readw_dbi(struct dw_pcie *p,int reg) { assert(p==&pci && reg==0x70+PCI_EXP_LNKCTL);return aspm_l1 ? PCI_EXP_LNKCTL_ASPM_L1 : 0; }
static bool pci_host_common_d3cold_possible(struct pci_host_bridge *b,bool *pme) { assert(b==&bridge);checks++;*pme=pme_capable;return eligible; }
static void pme_off(struct dw_pcie_rp *p) { assert(p==&pci.pp && powered);event('P'); }
static int dw_pcie_pme_turn_off(struct dw_pcie *p) { assert(p==&pci);event('P');return 0; }
static enum dw_pcie_ltssm get_ltssm(struct dw_pcie *p) { assert(p==&pci && powered);return ltssm; }
static enum dw_pcie_ltssm dw_pcie_get_ltssm(struct dw_pcie *p) { return get_ltssm(p); }
static void mdelay(int ms) { assert(ms==10); }
static void udelay(int us) { assert(us==1); }
static void dw_pcie_stop_link(struct dw_pcie *p) { assert(p==&pci && powered);event('L'); }
static void deinit(struct dw_pcie_rp *p) { assert(p==&pci.pp && powered);event('D');powered=false; }
static int init(struct dw_pcie_rp *p) { assert(p==&pci.pp && !powered && pci.suspended);event('I');if(fail_at==1)return -EIO;powered=true;return 0; }
static void post_init(struct dw_pcie_rp *p) { assert(p==&pci.pp);post_calls++; }
static int dw_pcie_setup_rc(struct dw_pcie_rp *p) { assert(p==&pci.pp && powered && pci.suspended);event('C');return fail_at==2 ? -EINVAL : 0; }
static int dw_pcie_start_link(struct dw_pcie *p) { assert(p==&pci && powered && pci.suspended);event('S');return fail_at==3 ? -ENODEV : 0; }
static int dw_pcie_wait_for_link(struct dw_pcie *p) { assert(p==&pci && powered && pci.suspended);event('W');return fail_at==4 ? -ETIMEDOUT : fail_at==5 ? -EIO : 0; }

/* ACTUAL FUNCTIONS */

static void reset(void) {
    host_ops=(struct dw_pcie_host_ops){.pme_turn_off=pme_off,.init=init,.deinit=deinit,.post_init=post_init};
    ops=(struct dw_pcie_ops){.get_ltssm=get_ltssm};
    pci=(struct dw_pcie){.pp={.ops=&host_ops,.bridge=&bridge,.msi_quiesced=true,.cfg_quiesced=true},.ops=&ops};
    link=eligible=aspm_l1=powered=true;pme_capable=false;ltssm=DW_PCIE_LTSSM_L2_IDLE;
    fail_at=checks=post_calls=n_events=0;memset(events,0,sizeof(events));
}
int main(void) {
    (void)pci_host_common_d3cold_possible;(void)dw_pcie_find_capability;(void)dw_pcie_readw_dbi;(void)dw_pcie_pme_turn_off;(void)mdelay;
    reset();assert(!dw_pcie_suspend_noirq_strict(&pci));
    assert(pci.suspended && !powered && checks==1);
    for(int up=0;up<2;up++) {
        reset();link=up;assert(!dw_pcie_suspend_noirq_strict(&pci));
        assert(pci.suspended && !powered && checks==1);
        assert(!strcmp(events,up ? "PLD" : "LD"));
        n_events=0;memset(events,0,sizeof(events));
        assert(!dw_pcie_resume_noirq_strict(&pci));
        assert(powered && !pci.suspended && !post_calls);
        assert(!strcmp(events,"ICSW") && pci.pp.cfg_quiesced && pci.pp.msi_quiesced);
    }
    for(int up=0;up<2;up++)for(int why=0;why<6;why++) {
        reset();link=up;
        if(why==0)eligible=false;
        if(why==1)pme_capable=true;
        if(why==2)pci.pp.cfg_quiesced=false;
        if(why==3)pci.pp.msi_quiesced=false;
        if(why==4)host_ops.pme_turn_off=NULL;
        if(why==5)ops.get_ltssm=NULL;
        assert(dw_pcie_suspend_noirq_strict(&pci)<0);
        assert(powered && !pci.suspended && !n_events);
    }
    reset();ltssm=DW_PCIE_LTSSM_L0;
    assert(!dw_pcie_suspend_noirq_strict(&pci) && pci.suspended && !powered);
    for(int failure=1;failure<=5;failure++) {
        reset();assert(!dw_pcie_suspend_noirq_strict(&pci));
        n_events=0;memset(events,0,sizeof(events));fail_at=failure;
        assert(dw_pcie_resume_noirq_strict(&pci)<0);
        assert(!powered && pci.suspended && !post_calls);
        assert(pci.pp.cfg_quiesced && pci.pp.msi_quiesced);
        if(failure==1)assert(!strcmp(events,"I"));
        if(failure==2)assert(!strcmp(events,"ICD"));
        if(failure==3)assert(!strcmp(events,"ICSLD"));
        if(failure>=4)assert(!strcmp(events,"ICSWLD"));
    }
    puts("PASS: DWC D3cold eligibility, link states, setup/start failures and deferred post-init");
}

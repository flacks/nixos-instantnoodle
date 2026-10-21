/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#define __maybe_unused
#define READ_ONCE(x) (x)
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
#define container_of(p,t,m) ((t *)((char *)(p)-offsetof(t,m)))
#define to_pci_dev(p) container_of(p,struct pci_dev,dev)
#define dev_get_drvdata(d) ((d)->data)
#define PM_SUSPEND_TO_IDLE 1
#define PM_SUSPEND_MEM 3
#define PCI_D0 0
#define MHI_EE_AMSS 2
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
#define MHI_PCI_DEV_POLL_ENABLED 2
#define HEALTH_CHECK_PERIOD 2
#define jiffies 1
#define system_long_wq NULL
struct device { void *data; struct device *parent; void *of_node; };
struct pci_dev { struct device dev; int current_state; bool is_virtfn; void *bus; };
struct pci_host_bridge { struct device dev; };
struct mhi_controller { int ee; };
struct mhi_fast_suspend_state { bool active; };
struct timer_list { bool pending; };
struct work_struct { int unused; };
struct mhi_pci_dev_info { int unused; };
struct mhi_pci_device { struct mhi_controller mhi_cntrl; struct mhi_fast_suspend_state fast_state;
 const struct mhi_pci_dev_info *info; unsigned long status;
 struct timer_list health_check_timer; struct work_struct recovery_work;
 bool fast_poll_was_enabled, fast_health_was_pending;
};
static const struct mhi_pci_dev_info mhi_embedded_sdx55_info={0},other_info={0};
static struct device host;
static struct pci_host_bridge bridge={.dev.parent=&host};
static bool machine=true,property=true,present=true;
static int pm_suspend_target_state=PM_SUSPEND_TO_IDLE;
static int runtime_depth,save_error,fast_error,resume_error,normal_error;
static int saves,fast_suspends,fast_resumes,normal_suspends,normal_resumes,recoveries,busy_marks;
static bool test_bit(int n,const unsigned long *v){return *v & (1UL<<n);}
static void set_bit(int n,unsigned long *v){*v|=1UL<<n;}
static void clear_bit(int n,unsigned long *v){*v&=~(1UL<<n);}
static bool test_and_set_bit(int n,unsigned long *v){bool b=test_bit(n,v);set_bit(n,v);return b;}
static struct pci_host_bridge *pci_find_host_bridge(void *bus){return &bridge;}
static bool of_machine_is_compatible(const char *s){assert(!strcmp(s,"oneplus,instantnoodle"));return machine;}
static bool device_property_read_bool(struct device *d,const char *s){assert(d==&host&&!strcmp(s,"oneplus,modem-fast-link-on"));return property;}
static void pm_runtime_disable(struct device *d){runtime_depth++;}
static void pm_runtime_enable(struct device *d){assert(runtime_depth>0);runtime_depth--;}
static int mhi_pci_runtime_suspend(struct device *d){normal_suspends++;return normal_error;}
static int mhi_pci_runtime_resume(struct device *d){normal_resumes++;return 0;}
static bool timer_delete_sync(struct timer_list *t){bool b=t->pending;t->pending=false;return b;}
static void cancel_work_sync(struct work_struct *w){}
static void mod_timer(struct timer_list *t,int expiry){assert(expiry==jiffies+HEALTH_CHECK_PERIOD);t->pending=true;}
static void mhi_pci_poll_stop(struct mhi_pci_device *p){clear_bit(MHI_PCI_DEV_POLL_ENABLED,&p->status);}
static void mhi_pci_poll_start(struct mhi_pci_device *p){assert(test_bit(MHI_PCI_DEV_STARTED,&p->status));set_bit(MHI_PCI_DEV_POLL_ENABLED,&p->status);}
static bool pci_device_is_present(struct pci_dev *p){return present;}
static int pci_save_state(struct pci_dev *p){assert(p->current_state==PCI_D0);saves++;return save_error;}
static int mhi_pm_fast_suspend(struct mhi_controller *c,struct mhi_fast_suspend_state *s){
 struct mhi_pci_device *p=container_of(c,struct mhi_pci_device,mhi_cntrl);
 assert(saves && !p->health_check_timer.pending && !test_bit(MHI_PCI_DEV_POLL_ENABLED,&p->status));
 fast_suspends++;s->active=!fast_error;return fast_error;
}
static int mhi_pm_fast_resume(struct mhi_controller *c,struct mhi_fast_suspend_state *s){assert(s->active && present);s->active=false;fast_resumes++;return resume_error;}
static void queue_work(void *queue,struct work_struct *w){struct mhi_pci_device *p=container_of(w,struct mhi_pci_device,recovery_work);assert(!test_bit(MHI_PCI_DEV_POLL_ENABLED,&p->status)&&!p->health_check_timer.pending);recoveries++;}
static void pm_runtime_mark_last_busy(struct device *d){busy_marks++;}
/* CALLBACKS */
int main(int argc,char **argv){
 assert(argc==2);const char *s=argv[1];
 struct mhi_pci_device m={.info=&mhi_embedded_sdx55_info,.mhi_cntrl.ee=MHI_EE_AMSS,.health_check_timer.pending=true};
 struct pci_dev p={.dev.data=&m,.current_state=PCI_D0};set_bit(MHI_PCI_DEV_STARTED,&m.status);set_bit(MHI_PCI_DEV_POLL_ENABLED,&m.status);
 if(!strcmp(s,"off"))property=false;
 if(!strcmp(s,"other-machine"))machine=false;
 if(!strcmp(s,"other-modem"))m.info=&other_info;
 if(!strcmp(s,"mem"))pm_suspend_target_state=PM_SUSPEND_MEM;
 if(!strcmp(s,"no-parent"))bridge.dev.parent=NULL;
 if(!strcmp(s,"not-started"))clear_bit(MHI_PCI_DEV_STARTED,&m.status);
 if(!strcmp(s,"bootstrap"))m.mhi_cntrl.ee=0;
 if(!strcmp(s,"inaccessible"))present=false;
 if(!strcmp(s,"save-failure"))save_error=-EIO;
 if(!strcmp(s,"fast-busy"))fast_error=-EBUSY;
 if(!strcmp(s,"no-workers")||!strcmp(s,"no-poll"))clear_bit(MHI_PCI_DEV_POLL_ENABLED,&m.status);
 if(!strcmp(s,"no-workers")||!strcmp(s,"no-timer"))m.health_check_timer.pending=false;
 if(!strcmp(s,"normal-failure")){property=false;normal_error=-EBUSY;}
 if(!strcmp(s,"already-suspended"))set_bit(MHI_PCI_DEV_SUSPENDED,&m.status);
 unsigned long before=m.status;bool timer_before=m.health_check_timer.pending;
 bool scoped=property&&machine&&m.info==&mhi_embedded_sdx55_info&&pm_suspend_target_state==PM_SUSPEND_TO_IDLE&&bridge.dev.parent;
 bool fail=scoped&&(!test_bit(MHI_PCI_DEV_STARTED,&m.status)||m.mhi_cntrl.ee!=MHI_EE_AMSS||!present||save_error||fast_error||test_bit(MHI_PCI_DEV_SUSPENDED,&m.status));
 int ret=mhi_pci_suspend(&p.dev);
 if(fail||normal_error){assert(ret<0 && runtime_depth==0 && !m.fast_state.active);assert(m.status==before && m.health_check_timer.pending==timer_before);puts(s);return 0;}
 assert(!ret&&runtime_depth==1&&p.current_state==PCI_D0);
 if(scoped){assert(saves==1&&fast_suspends==1&&!normal_suspends&&m.fast_state.active);assert(!m.health_check_timer.pending&&!test_bit(MHI_PCI_DEV_POLL_ENABLED,&m.status));}
 else assert(normal_suspends==1&&!fast_suspends);
 /* Resume must follow the successful pair, even if the selection changes. */
 property=false;
 if(!strcmp(s,"resume-failure"))resume_error=-EIO;
 if(!strcmp(s,"resume-inaccessible"))present=false;
 ret=mhi_pci_resume(&p.dev);assert(!ret&&runtime_depth==0&&!m.fast_state.active);
 if(scoped){assert(!test_bit(MHI_PCI_DEV_SUSPENDED,&m.status)&&!normal_resumes);assert(fast_resumes==present);
  bool recovery=resume_error||!present;assert(recoveries==recovery);
  if(!recovery){assert(test_bit(MHI_PCI_DEV_POLL_ENABLED,&m.status)==test_bit(MHI_PCI_DEV_POLL_ENABLED,&before));assert(m.health_check_timer.pending==timer_before);}
 }else assert(normal_resumes==1);
 puts(s);
}

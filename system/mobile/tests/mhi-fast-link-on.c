/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef uint32_t u32;
enum mhi_state { MHI_STATE_M0=2, MHI_STATE_M1=3, MHI_STATE_M2=4,
 MHI_STATE_M3=5, MHI_STATE_M3_FAST=6, MHI_STATE_MAX=256 };
enum mhi_pm_state { MHI_PM_DISABLE=1, MHI_PM_M0=4, MHI_PM_M2=8,
 MHI_PM_M3_ENTER=16, MHI_PM_M3=32, MHI_PM_SYS_ERR_DETECT=256 };
enum mhi_ee_type { MHI_EE_AMSS=2, MHI_EE_RDDM=3 };
#define MHI_PM_IN_ERROR_STATE(s) ((s)>=128)
#define MHI_ER_CTRL 1
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x,v) ((x)=(v))
struct tasklet_struct { int depth; };
struct mhi_event { bool offload_ev; int data_type; struct tasklet_struct task; };
struct mhi_fast_suspend_state { u32 pm_state; enum mhi_state dev_state; bool active; };
struct mhi_controller {
 unsigned pm_state; enum mhi_state dev_state; int ee, pending_pkts, dev_wake;
 int pm_lock, state_event; unsigned total_ev_rings; struct mhi_event *mhi_event;
 void (*wake_get)(struct mhi_controller *, bool);
 void (*wake_put)(struct mhi_controller *, bool);
};
static int locks, kicks, m0_transitions, wake_gets, wake_puts;
static bool reject_transition;
static enum mhi_state wire_state=MHI_STATE_M0;
static enum mhi_ee_type wire_ee=MHI_EE_AMSS;
#define write_lock_irq(p) do { (void)(p); assert(!locks); locks++; } while(0)
#define write_unlock_irq(p) do { (void)(p); assert(locks==1); locks--; } while(0)
#define read_lock_bh(p) write_lock_irq(p)
#define read_unlock_bh(p) write_unlock_irq(p)
#define atomic_read(p) (*(p))
#define wake_up_all(p) ((void)(p))
static void tasklet_disable(struct tasklet_struct *t) { assert(!locks); assert(!t->depth); t->depth++; }
static void tasklet_enable(struct tasklet_struct *t) { assert(!locks); assert(t->depth==1); t->depth--; }
static int mhi_irq_handler(int irq, struct mhi_event *e) { (void)irq; assert(!locks && !e->task.depth && !e->offload_ev); kicks++; return 0; }
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller *c, enum mhi_pm_state to) {
 assert(locks==1);
 if(reject_transition && to==MHI_PM_M3_ENTER) return c->pm_state;
 c->pm_state=to; return to;
}
static enum mhi_state mhi_get_mhi_state(struct mhi_controller *c) { (void)c; assert(locks==1); return wire_state; }
static enum mhi_ee_type mhi_get_exec_env(struct mhi_controller *c) { (void)c; assert(locks==1); return wire_ee; }
static int mhi_pm_m0_transition(struct mhi_controller *c) { assert(!locks); m0_transitions++; c->pm_state=MHI_PM_M0; c->dev_state=MHI_STATE_M0; return 0; }
static void get(struct mhi_controller *c, bool force) { (void)c; assert(locks && force); wake_gets++; }
static void put(struct mhi_controller *c, bool force) { (void)c; assert(locks && force); wake_puts++; }
/* CALLBACKS */
int main(int argc,char **argv) {
 assert(argc==2); const char *s=argv[1];
 struct mhi_event ev[3]={{.data_type=MHI_ER_CTRL},{0},{.offload_ev=true}};
 struct mhi_controller c={.pm_state=MHI_PM_M0,.dev_state=MHI_STATE_M0,.ee=MHI_EE_AMSS,
 .mhi_event=ev,.total_ev_rings=3,.wake_get=get,.wake_put=put};
 struct mhi_fast_suspend_state saved={0};
 bool m2=!strcmp(s,"m2"); if(m2){c.pm_state=MHI_PM_M2;c.dev_state=wire_state=MHI_STATE_M2;}
 if(!strcmp(s,"m1")) c.dev_state=wire_state=MHI_STATE_M1;
 if(!strcmp(s,"pending")) c.pending_pkts=1;
 if(!strcmp(s,"wake-vote")) c.dev_wake=1;
 if(!strcmp(s,"disabled")) c.pm_state=MHI_PM_DISABLE;
 if(!strcmp(s,"error")) c.pm_state=MHI_PM_SYS_ERR_DETECT;
 if(!strcmp(s,"bootstrap")) c.ee=0;
 if(!strcmp(s,"invalid-state")) c.dev_state=MHI_STATE_M3;
 if(!strcmp(s,"already-suspended")) saved.active=true;
 if(!strcmp(s,"transition-failure")) {c.pm_state=MHI_PM_M2;c.dev_state=MHI_STATE_M2;reject_transition=true;}
 unsigned old_pm=c.pm_state; enum mhi_state old_dev=c.dev_state; bool old_active=saved.active;
 bool refuse=c.pending_pkts||c.dev_wake||c.pm_state==MHI_PM_DISABLE||c.pm_state==MHI_PM_SYS_ERR_DETECT||c.ee!=MHI_EE_AMSS||c.dev_state==MHI_STATE_M3||saved.active||reject_transition;
 int ret=mhi_pm_fast_suspend(&c,&saved);
 assert(!locks && !ev[0].task.depth && !ev[1].task.depth && !ev[2].task.depth);
 if(refuse) {assert(ret<0 && c.pm_state==old_pm && c.dev_state==old_dev && saved.active==old_active); puts(s);return 0;}
 assert(!ret && saved.active && saved.pm_state==old_pm && saved.dev_state==old_dev);
 assert(c.pm_state==MHI_PM_M3 && c.dev_state==MHI_STATE_M3_FAST);
 assert(!m0_transitions && !wake_gets && !wake_puts);
 /* A repeated suspend must not overwrite the only saved state. */
 assert(mhi_pm_fast_suspend(&c,&saved)<0 && saved.pm_state==old_pm);
 bool fault=!strncmp(s,"resume-",7);
 if(!strcmp(s,"resume-error")) c.pm_state=MHI_PM_SYS_ERR_DETECT;
 if(!strcmp(s,"resume-rddm")) wire_ee=MHI_EE_RDDM;
 if(!strcmp(s,"resume-unreadable")) wire_state=MHI_STATE_MAX;
 if(!strcmp(s,"resume-wire-m3")) wire_state=MHI_STATE_M3;
 ret=mhi_pm_fast_resume(&c,&saved);
 assert(!saved.active && !locks && !ev[0].task.depth && !ev[1].task.depth);
 if(fault) {assert(ret<0 && !m0_transitions && !wake_gets); if(!strcmp(s,"resume-error"))assert(c.pm_state==MHI_PM_SYS_ERR_DETECT);}
 else { assert(!ret && c.pm_state==old_pm); assert(m0_transitions==!m2 && wake_gets==m2 && wake_puts==m2); assert(kicks>=2); }
 int before=kicks;assert(mhi_pm_fast_resume(&c,&saved)<0 && before==kicks);
 puts(s);
}

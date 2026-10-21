/* SPDX-License-Identifier: GPL-2.0-only */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
typedef uintptr_t dma_addr_t;
typedef int irqreturn_t;
#define IRQ_HANDLED 1
#define IRQ_WAKE_THREAD 2
#define MHI_STATE_M0 2
#define MHI_STATE_M3_FAST 6
#define MHI_CB_PENDING_DATA 1
#define READ_ONCE(x) (x)
#define le64_to_cpu(x) (x)
#define dev_dbg(...) ((void)0)
#define dev_err(...) ((void)0)
struct device { bool wakeup; };
struct mhi_device { struct device dev; };
struct mhi_chan { struct mhi_device *mhi_dev; };
struct mhi_event_ctxt { dma_addr_t rp; };
struct mhi_ctxt { struct mhi_event_ctxt *er_ctxt; };
struct mhi_controller { struct mhi_device *mhi_dev; struct mhi_ctxt *mhi_ctxt; int dev_state, state_event; };
struct mhi_ring { void *rp; };
struct mhi_event { struct mhi_controller *mhi_cntrl; struct mhi_ring ring; unsigned er_index; bool cl_manage; struct mhi_chan *mhi_chan; int task; };
static unsigned hard_wakes, tasks, notifies, waiters;
static bool pointer_valid=true;
static bool device_may_wakeup(struct device *d) { return d->wakeup; }
static void pm_wakeup_hard_event(struct device *d) { assert(d->wakeup); hard_wakes++; }
static bool is_valid_ring_ptr(struct mhi_ring *r,dma_addr_t p) { return pointer_valid; }
static void *mhi_to_virtual(struct mhi_ring *r,dma_addr_t p) { return (void *)p; }
static void mhi_notify(struct mhi_device *d,int event) { assert(event==MHI_CB_PENDING_DATA);notifies++; }
static void tasklet_schedule(int *t) { tasks++; }
static void wake_up_all(int *w) { waiters++; }
/* CALLBACKS */
int main(void) {
 struct mhi_device dev={.dev.wakeup=true};struct mhi_chan chan={.mhi_dev=&dev};
 struct mhi_event_ctxt ctxt={.rp=2};struct mhi_ctxt ctx={.er_ctxt=&ctxt};
 struct mhi_controller c={.mhi_dev=&dev,.mhi_ctxt=&ctx,.dev_state=MHI_STATE_M3_FAST};
 struct mhi_event e={.mhi_cntrl=&c,.ring.rp=(void *)1,.mhi_chan=&chan};
 assert(mhi_irq_handler(1,&e)==IRQ_HANDLED && hard_wakes==1 && !tasks && !notifies);
 e.cl_manage=true;
 assert(mhi_irq_handler(1,&e)==IRQ_HANDLED && hard_wakes==2 && !tasks && !notifies);
 /* Empty, malformed and freed rings never wake or invoke clients. */
 ctxt.rp=1; mhi_irq_handler(1,&e);assert(hard_wakes==2);
 ctxt.rp=2;pointer_valid=false;mhi_irq_handler(1,&e);assert(hard_wakes==2);
 pointer_valid=true;c.mhi_ctxt=NULL;mhi_irq_handler(1,&e);assert(hard_wakes==2);c.mhi_ctxt=&ctx;
 /* Intentional wake disable still defers consumption until normal resume. */
 dev.dev.wakeup=false;mhi_irq_handler(1,&e);assert(hard_wakes==2 && !notifies);
 dev.dev.wakeup=true;assert(mhi_intvec_handler(1,&c)==IRQ_HANDLED && hard_wakes==3 && !waiters);
 c.dev_state=MHI_STATE_M0;mhi_irq_handler(1,&e);assert(notifies==1 && hard_wakes==3);
 e.cl_manage=false;mhi_irq_handler(1,&e);assert(tasks==1 && hard_wakes==3);
 assert(mhi_intvec_handler(1,&c)==IRQ_WAKE_THREAD && waiters==1);
 puts("PASS: real IRQ fast wake, empty/invalid/freed rings, wake disable and ordinary dispatch");
}

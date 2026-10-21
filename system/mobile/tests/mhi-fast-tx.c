/* SPDX-License-Identifier: GPL-2.0-only */

#include <stdbool.h>
#include <assert.h>
#include <errno.h>
#include <stdio.h>
#define DMA_TO_DEVICE 1
#define DMA_FROM_DEVICE 2
#define MHI_STATE_M3_FAST 6
#define MHI_PM_M3 32
#define MHI_PM_IN_ERROR_STATE(s) false
#define MHI_DB_ACCESS_VALID(c) ((c)->pm_state != MHI_PM_M3)
#define unlikely(x) (x)
#define likely(x) (x)
#define read_lock_irqsave(p,f) do { (void)(p); (f)=0; } while (0)
#define read_unlock_irqrestore(p,f) do { (void)(p); (void)(f); } while (0)
#define atomic_inc(p) (++*(p))
struct device { bool runtime_disabled, wakeup; };
#define READ_ONCE(x) (x)
struct mhi_ring { int unused; };
struct mhi_chan { struct mhi_ring tre_ring; int dir; };
struct mhi_controller { struct mhi_device *mhi_dev; struct device *cntrl_dev; int pm_state,dev_state,pending_pkts,pm_lock; int (*runtime_get)(struct mhi_controller *); void (*runtime_put)(struct mhi_controller *); void (*wake_toggle)(struct mhi_controller *); };
struct mhi_device { struct device dev; struct mhi_controller *mhi_cntrl; struct mhi_chan *ul_chan,*dl_chan; };
struct mhi_buf_info { int unused; };
enum dma_data_direction { unused_dir };
enum mhi_flags { unused_flags };
static int hard_wakes,dbs, runtime_requests;
static int pm_runtime_get(struct device *d) { assert(d->runtime_disabled); runtime_requests++; return 1; }
static int mhi_is_ring_full(struct mhi_controller *c,struct mhi_ring *r) { (void)c;(void)r;return 0; }
static int mhi_gen_tre(struct mhi_controller *c,struct mhi_chan *ch,struct mhi_buf_info *b,enum mhi_flags f) { (void)c;(void)ch;(void)b;(void)f;return 0; }
static void mhi_ring_chan_db(struct mhi_controller *c,struct mhi_chan *ch) { (void)c;(void)ch;dbs++; }
static void put(struct mhi_controller *c) {(void)c;}
static void toggle(struct mhi_controller *c) {(void)c;}
static bool device_may_wakeup(struct device *d) { return d->wakeup; }
static void pm_wakeup_hard_event(struct device *d) { assert(d->wakeup); hard_wakes++; }
/* CALLBACKS */
int main(void) {
 struct device d={.runtime_disabled=true};
 struct mhi_controller c={.cntrl_dev=&d,.pm_state=MHI_PM_M3,.dev_state=MHI_STATE_M3_FAST,.runtime_get=mhi_pci_runtime_get,.runtime_put=put,.wake_toggle=toggle};
 struct mhi_chan tx={.dir=DMA_TO_DEVICE};struct mhi_device m={.mhi_cntrl=&c,.ul_chan=&tx};struct mhi_buf_info bi={0};
 c.mhi_dev=&m; m.dev.wakeup=true;
 int rc=mhi_queue(&m,&bi,DMA_TO_DEVICE,0);
 assert(rc==0 && c.pending_pkts==1 && runtime_requests==1 && dbs==0 && hard_wakes==1);
 m.dev.wakeup=false; mhi_queue(&m,&bi,DMA_TO_DEVICE,0); assert(hard_wakes==1 && c.pending_pkts==2);
 m.dev.wakeup=true; c.dev_state=2;c.pm_state=4;mhi_queue(&m,&bi,DMA_TO_DEVICE,0);
 assert(hard_wakes==1 && dbs==1 && c.pending_pkts==3 && runtime_requests==3);
 puts("PASS: real late host TX wakes fast sleep, respects wake disable, preserves ordinary TX");
 return 0;
}

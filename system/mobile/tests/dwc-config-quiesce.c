/* Actual-source fixture; hardware/topology doubles only. Jean Lucas <jean@4ray.co>. */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

typedef uint32_t u32;
#define __iomem
#define EXPORT_SYMBOL_GPL(name)
#define might_sleep() ((void)0)
#define PCIBIOS_SUCCESSFUL 0
#define PCIBIOS_DEVICE_NOT_FOUND 0x86
#define PCIBIOS_SET_FAILED 0x88
#define PCI_SLOT(x) (((x) >> 3) & 31)
#define PCI_FUNC(x) ((x) & 7)
#define PCIE_ATU_BUS(x) ((x) << 24)
#define PCIE_ATU_DEV(x) ((x) << 19)
#define PCIE_ATU_FUNC(x) ((x) << 16)
#define PCIE_ATU_TYPE_CFG0 4
#define PCIE_ATU_TYPE_CFG1 5
#define PCIE_ATU_TYPE_IO 2

static atomic_int checks;
#define EQ(got, want) do { long long g = (got), w = (want); atomic_fetch_add(&checks, 1); \
 if (g != w) { fprintf(stderr, "%s:%d %s: got %lld expected %lld\n", __func__, __LINE__, #got, g, w); exit(1); } } while (0)
static _Thread_local int locked;
static pthread_mutex_t sync_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t sync_cond = PTHREAD_COND_INITIALIZER;
static bool entered, release_access, closer_waiting;
static atomic_bool closed __attribute__((unused));
static int pause_at; /* 1: mapped data read/write, 2: I/O window restore */
static __attribute__((unused)) void lock(pthread_mutex_t *l)
{
 int ret = pthread_mutex_trylock(l);
 if (ret == EBUSY) {
  pthread_mutex_lock(&sync_lock);
  closer_waiting = true;
  pthread_cond_broadcast(&sync_cond);
  pthread_mutex_unlock(&sync_lock);
  ret = pthread_mutex_lock(l);
 }
 EQ(ret, 0); locked++;
}
static __attribute__((unused)) void unlock(pthread_mutex_t *l) { locked--; EQ(pthread_mutex_unlock(l), 0); }
#define raw_spin_lock_irqsave(l, f) do { (f) = 0; lock(l); } while (0)
#define raw_spin_unlock_irqrestore(l, f) do { (void)(f); unlock(l); } while (0)
struct pci_bus;
struct pci_dev { struct pci_bus *bus, *subordinate; };
struct pci_ops {
 void *(*map_bus)(struct pci_bus *, unsigned int, int);
 int (*read)(struct pci_bus *, unsigned int, int, int, u32 *);
 int (*write)(struct pci_bus *, unsigned int, int, int, u32);
};
struct list_head { struct list_head *next, *prev; };
#define list_entry(p, type, member) ((type *)((char *)(p) - offsetof(type, member)))
#define list_for_each_entry(pos, head, member) \
 for (pos = list_entry((head)->next, __typeof__(*pos), member); \
      &pos->member != (head); pos = list_entry(pos->member.next, __typeof__(*pos), member))
static void list_init(struct list_head *l) { l->next = l->prev = l; }
static void list_add_tail(struct list_head *l, struct list_head *h)
{ l->next = h; l->prev = h->prev; h->prev->next = l; h->prev = l; }
struct pci_bus {
 void *sysdata; struct pci_ops *ops; struct pci_bus *parent; unsigned int number;
 struct list_head children, node;
};
static int pci_bus_sem __attribute__((unused)), topology_depth;
#define down_read(s) do { (void)(s); topology_depth++; } while (0)
#define up_read(s) do { (void)(s); topology_depth--; } while (0)
struct pci_host_bridge { struct pci_bus *bus; void *sysdata; struct pci_ops *ops, *child_ops; };
struct dw_pcie_rp {
 struct pci_host_bridge *bridge;
 pthread_mutex_t cfg_lock;
 bool cfg_quiesced, native_ecam, ecam_enabled, cfg0_io_shared;
 uint64_t cfg0_base, io_base, io_bus_addr;
 u32 cfg0_size, io_size;
 void *va_cfg0_base;
};
struct dw_pcie { struct dw_pcie_rp pp; void *dbi_base; uint64_t parent_bus_offset; };
#define to_dw_pcie_from_pp(pp) ((struct dw_pcie *)((char *)(pp) - offsetof(struct dw_pcie, pp)))
struct dw_pcie_ob_atu_cfg { int type; uint64_t parent_bus_addr, pci_addr, size; };
static struct pci_ops dw_pcie_ops, dw_child_pcie_ops;
static struct pci_dev devices[3];
static int nr_devices, touches, mappings, io_restores, reads, writes;
static bool link_up = true, fail_cfg, fail_io;
static bool pci_is_root_bus(struct pci_bus *b) { return !b->parent; }
static __attribute__((unused)) void pci_walk_bus(struct pci_bus *bus, int (*cb)(struct pci_dev *, void *), void *data)
{
 (void)bus;
 for (int i = 0; i < nr_devices; ++i) if (cb(&devices[i], data)) return;
}
static void hardware(int at)
{
 if (HAVE_PAIR) EQ(locked, 1);
 touches++;
 if (pause_at != at || !at) return;
 pthread_mutex_lock(&sync_lock);
 entered = true; pthread_cond_broadcast(&sync_cond);
 while (!release_access) pthread_cond_wait(&sync_cond, &sync_lock);
 pthread_mutex_unlock(&sync_lock);
}
static bool dw_pcie_link_up(struct dw_pcie *pci) { (void)pci; hardware(0); return link_up; }
static int dw_pcie_prog_outbound_atu(struct dw_pcie *pci, struct dw_pcie_ob_atu_cfg *atu)
{
 (void)pci;
 if (atu->type == PCIE_ATU_TYPE_IO) { hardware(2); io_restores++; return fail_io ? -EIO : 0; }
 hardware(0); mappings++; return fail_cfg ? -EIO : 0;
}
static u32 rd(void *p, int bytes) { hardware(1); reads++; u32 v = 0; memcpy(&v, p, bytes); return v; }
static void wr(u32 v, void *p, int bytes) { hardware(1); writes++; memcpy(p, &v, bytes); }
#define readb(p) rd(p, 1)
#define readw(p) rd(p, 2)
#define readl(p) rd(p, 4)
#define writeb(v,p) wr(v,p,1)
#define writew(v,p) wr(v,p,2)
#define writel(v,p) wr(v,p,4)

/* ACTUAL C */

struct fixture { struct dw_pcie pci; struct pci_host_bridge bridge; struct pci_bus root, child, empty, vf; uint8_t dbi[4096], cfg[4096]; };
static void init(struct fixture *f)
{
 memset(f, 0, sizeof(*f));
 EQ(pthread_mutex_init(&f->pci.pp.cfg_lock, NULL), 0);
 f->pci.pp.bridge = &f->bridge; f->pci.dbi_base = f->dbi;
 f->pci.pp.va_cfg0_base = f->cfg; f->pci.pp.cfg0_base = 0x100000; f->pci.pp.cfg0_size = 4096;
 f->pci.pp.io_base = 0x200000; f->pci.pp.io_size = 256;
 f->root = (struct pci_bus){ .sysdata = &f->pci.pp, .ops = &dw_pcie_ops, .number = 0 };
 f->child = (struct pci_bus){ .sysdata = &f->pci.pp, .ops = &dw_child_pcie_ops, .parent = &f->root, .number = 1 };
 f->empty = (struct pci_bus){ .sysdata = &f->pci.pp, .ops = &dw_child_pcie_ops, .parent = &f->child, .number = 2 };
 f->vf = (struct pci_bus){ .sysdata = &f->pci.pp, .ops = &dw_child_pcie_ops, .parent = &f->child, .number = 3 };
 list_init(&f->root.children); list_init(&f->child.children);
 list_init(&f->empty.children); list_init(&f->vf.children);
 list_add_tail(&f->child.node, &f->root.children);
 list_add_tail(&f->empty.node, &f->child.children);
 /* A VF bus is a real child, without a bridge device's subordinate pointer. */
 list_add_tail(&f->vf.node, &f->child.children);
 f->bridge = (struct pci_host_bridge){ .bus = &f->root, .sysdata = &f->pci.pp, .ops = &dw_pcie_ops, .child_ops = &dw_child_pcie_ops };
 devices[0] = (struct pci_dev){ .bus = &f->root, .subordinate = &f->child };
 devices[1] = (struct pci_dev){ .bus = &f->child, .subordinate = &f->empty };
 nr_devices = 2; touches = mappings = io_restores = reads = writes = 0;
 link_up = true; fail_cfg = fail_io = false; pause_at = 0;
}
static void done(struct fixture *f) { EQ(topology_depth, 0); EQ(pthread_mutex_destroy(&f->pci.pp.cfg_lock), 0); }
static void accesses(struct fixture *f)
{
 struct pci_bus *buses[] = { &f->root, &f->child, &f->empty, &f->vf };
 f->pci.pp.cfg0_io_shared = true;
 f->pci.pp.cfg_quiesced = true;
 for (unsigned int b = 0; b < 4; ++b) for (int sz = 1; sz <= 4; sz *= 2) {
  u32 val = 0;
  EQ(buses[b]->ops->read(buses[b], 0, 4, sz, &val), PCIBIOS_DEVICE_NOT_FOUND);
  EQ(val, 0xffffffffU);
  EQ(buses[b]->ops->write(buses[b], 0, 4, sz, 42), PCIBIOS_DEVICE_NOT_FOUND);
  EQ(touches, 0);
 }
 f->pci.pp.cfg_quiesced = false;
 for (unsigned int b = 0; b < 4; ++b) for (int sz = 1; sz <= 4; sz *= 2) {
  u32 val = 0;
  EQ(buses[b]->ops->write(buses[b], 0, 4, sz, 42), 0);
  EQ(buses[b]->ops->read(buses[b], 0, 4, sz, &val), 0); EQ(val, 42);
 }
 EQ(reads, 12); EQ(writes, 12); EQ(io_restores, 18);
 u32 val = 17;
 EQ(f->root.ops->read(&f->root, 8, 0, 4, &val), PCIBIOS_DEVICE_NOT_FOUND);
 link_up = false;
 EQ(f->child.ops->read(&f->child, 0, 0, 4, &val), PCIBIOS_DEVICE_NOT_FOUND);
 EQ(f->child.ops->write(&f->child, 0, 0, 4, 0), PCIBIOS_DEVICE_NOT_FOUND);
 link_up = true; fail_cfg = true;
 EQ(f->child.ops->read(&f->child, 0, 0, 4, &val), PCIBIOS_DEVICE_NOT_FOUND);
 EQ(f->child.ops->write(&f->child, 0, 0, 4, 0), PCIBIOS_DEVICE_NOT_FOUND);
 fail_cfg = false; fail_io = true;
 EQ(f->child.ops->read(&f->child, 0, 0, 4, &val), PCIBIOS_SET_FAILED);
 EQ(f->child.ops->write(&f->child, 0, 0, 4, 0), PCIBIOS_SET_FAILED);
 fail_io = false; EQ(locked, 0);
}
#if HAVE_PAIR
static void lifecycle(struct fixture *f)
{
 EQ(dw_pcie_config_restore(&f->pci.pp), -EINVAL);
 for (int i = 0; i < 17; ++i) {
  switch (i) {
  case 0: f->pci.pp.ecam_enabled = true; break;
  case 1: f->pci.pp.native_ecam = true; break;
  case 2: f->pci.pp.bridge = NULL; break;
  case 3: f->bridge.bus = NULL; break;
  case 4: f->bridge.ops = NULL; break;
  case 5: f->bridge.child_ops = NULL; break;
  case 6: f->bridge.sysdata = NULL; break;
  case 7: f->root.ops = NULL; break;
  case 8: f->root.sysdata = NULL; break;
  case 9: f->child.ops = NULL; break;
  case 10: f->child.sysdata = NULL; break;
  case 11: f->empty.ops = NULL; break;
  case 12: f->empty.sysdata = NULL; break;
  case 13: f->root.parent = &f->child; break;
  case 14: devices[1].bus = &f->empty; f->empty.ops = NULL; devices[1].subordinate = NULL; break;
  case 15: f->vf.ops = NULL; break;
  case 16: f->vf.sysdata = NULL; break;
  }
  EQ(dw_pcie_config_quiesce(&f->pci.pp), -EOPNOTSUPP);
  EQ(f->pci.pp.cfg_quiesced, false); EQ(touches, 0);
  done(f); init(f);
 }
 EQ(dw_pcie_config_quiesce(&f->pci.pp), 0);
 EQ(dw_pcie_config_quiesce(&f->pci.pp), -EBUSY);
 EQ(touches, 0); EQ(f->pci.pp.cfg_quiesced, true);
 /* A closed gate remains closed indefinitely; reopening requires the owner. */
 u32 val = 0;
 for (int i = 0; i < 50; ++i) EQ(f->child.ops->read(&f->child, 0, 0, 4, &val), PCIBIOS_DEVICE_NOT_FOUND);
 EQ(touches, 0);
 struct fixture other; init(&other);
 EQ(other.root.ops->read(&other.root, 0, 0, 4, &val), 0); done(&other);
 EQ(dw_pcie_config_restore(&f->pci.pp), 0);
 EQ(f->pci.pp.cfg_quiesced, false);
 EQ(f->child.ops->read(&f->child, 0, 0, 4, &val), 0);
 EQ(dw_pcie_config_restore(&f->pci.pp), -EINVAL);
}
struct worker { struct pci_bus *bus; struct dw_pcie_rp *pp; bool write; };
static void *access_worker(void *arg)
{
 struct worker *w = arg; u32 val;
 int ret = w->write ? w->bus->ops->write(w->bus, 0, 4, 4, 72) : w->bus->ops->read(w->bus, 0, 4, 4, &val);
 EQ(ret, 0); return NULL;
}
static void *close_worker(void *arg)
{
 struct worker *w = arg; EQ(dw_pcie_config_quiesce(w->pp), 0); atomic_store(&closed, true); return NULL;
}
static void wait_for(bool *condition)
{
 struct timespec limit; clock_gettime(CLOCK_REALTIME, &limit); limit.tv_sec += 3;
 while (!*condition) EQ(pthread_cond_timedwait(&sync_cond, &sync_lock, &limit), 0);
}
static void race(struct fixture *f, bool child, bool write, int pause)
{
 struct worker w = { .bus = child ? &f->child : &f->root, .pp = &f->pci.pp, .write = write };
 pthread_t a, c;
 pause_at = pause; f->pci.pp.cfg0_io_shared = true;
 entered = release_access = closer_waiting = false; atomic_store(&closed, false);
 EQ(pthread_create(&a, NULL, access_worker, &w), 0);
 pthread_mutex_lock(&sync_lock); wait_for(&entered); pthread_mutex_unlock(&sync_lock);
 EQ(pthread_create(&c, NULL, close_worker, &w), 0);
 pthread_mutex_lock(&sync_lock); wait_for(&closer_waiting);
 EQ(atomic_load(&closed), false); release_access = true; pthread_cond_broadcast(&sync_cond); pthread_mutex_unlock(&sync_lock);
 EQ(pthread_join(a, NULL), 0); EQ(pthread_join(c, NULL), 0);
 EQ(atomic_load(&closed), true); pause_at = 0;
 int before = touches; u32 val = 0;
 EQ(w.bus->ops->read(w.bus, 0, 4, 4, &val), PCIBIOS_DEVICE_NOT_FOUND); EQ(val, 0xffffffffU);
 EQ(w.bus->ops->write(w.bus, 0, 4, 4, 99), PCIBIOS_DEVICE_NOT_FOUND); EQ(touches, before);
 EQ(dw_pcie_config_restore(w.pp), 0);
}
#endif
int main(void)
{
 struct fixture f; init(&f); accesses(&f); done(&f);
 if (TEST_ALL) {
#if HAVE_PAIR
  init(&f); lifecycle(&f); done(&f);
  for (int i = 0; i < 20; ++i) for (int ch = 0; ch < 2; ++ch) for (int wrt = 0; wrt < 2; ++wrt) {
   init(&f); race(&f, ch, wrt, 1); done(&f);
   if (ch) { init(&f); race(&f, ch, wrt, 2); done(&f); }
  }
#else
  EQ(HAVE_PAIR, 1);
#endif
 }
 printf("PASS: %d assertions, real config ops/map/MMIO paths%s\n", atomic_load(&checks), TEST_ALL ? ", lifecycle and races" : "");
 return 0;
}

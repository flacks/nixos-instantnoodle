/* SPDX-License-Identifier: GPL-2.0-only */
/* Jean Lucas <jean@4ray.co>. Host locks are real; DBI/GIC are mocked. */
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

typedef uint32_t u32;
#define MAX_MSI_CTRLS 8
#define MAX_MSI_IRQS 256
#define MAX_MSI_IRQS_PER_CTRL 32
#define MSI_REG_CTRL_BLOCK_SIZE 12
#define PCIE_MSI_INTR0_MASK 0x82c
#define PCIE_MSI_INTR0_STATUS 0x830
#define BIT(n) (1U << (n))
#define __maybe_unused __attribute__((unused))
#define READ_ONCE(x) (x)
#define might_sleep() ((void)0)
static atomic_uint assertions;
#define CHECK(expr, expected) do { \
    long value_ = (long)(expr), expected_ = (long)(expected); assertions++; \
    if (value_ != expected_) { \
        fprintf(stderr, "%s:%d: %s: got %ld, expected %ld\n", \
                __FILE__, __LINE__, #expr, value_, expected_); exit(1); \
    } \
} while (0)
static _Thread_local unsigned lock_depth;
static pthread_mutex_t event_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t event_cv = PTHREAD_COND_INITIALIZER;
static bool pause_read, pause_write, reached_pause, release_pause, sync_waiting;
static unsigned contended;
static void pause_access(bool reading)
{
    CHECK(pthread_mutex_lock(&event_lock), 0);
    if ((reading ? pause_read : pause_write) && !reached_pause) {
        reached_pause = true;
        CHECK(pthread_cond_broadcast(&event_cv), 0);
        while (!release_pause) CHECK(pthread_cond_wait(&event_cv, &event_lock), 0);
    }
    CHECK(pthread_mutex_unlock(&event_lock), 0);
}
static pthread_mutex_t *lock_guard(pthread_mutex_t *lock)
{
    int ret = pthread_mutex_trylock(lock);
    if (ret == EBUSY) {
        CHECK(pthread_mutex_lock(&event_lock), 0);
        contended++;
        CHECK(pthread_cond_broadcast(&event_cv), 0);
        CHECK(pthread_mutex_unlock(&event_lock), 0);
        ret = pthread_mutex_lock(lock);
    }
    CHECK(ret, 0); lock_depth++; return lock;
}
static void unlock_guard(pthread_mutex_t **lock)
{ lock_depth--; CHECK(pthread_mutex_unlock(*lock), 0); }
#define GUARD_IMPL(n) pthread_mutex_t *guard_##n __attribute__((cleanup(unlock_guard))) = lock_guard
#define GUARD(n) GUARD_IMPL(n)
#define guard(kind) GUARD(__LINE__)
#define for_each_set_bit(pos, bits, count) \
    for ((pos) = 0; (pos) < (count); (pos)++) if (*(bits) & (1UL << (pos)))

struct irq_data;
struct irq_chip {
    void (*irq_mask)(struct irq_data *);
    void (*irq_disable)(struct irq_data *);
    void (*irq_unmask)(struct irq_data *);
    void (*irq_eoi)(struct irq_data *);
    void (*irq_mask_ack)(struct irq_data *);
    void (*irq_ack)(struct irq_data *);
};
#define IRQ_DISABLE_UNLAZY 1
#define IRQCHIP_STATE_ACTIVE 1
struct dw_pcie;
struct dw_pcie_rp {
    pthread_mutex_t lock;
    bool msi_quiesced, use_imsi_rx;
    unsigned num_vectors;
    u32 irq_mask[MAX_MSI_CTRLS];
    int msi_irq[MAX_MSI_CTRLS];
    void *irq_domain;
    struct irq_chip *msi_irq_chip;
    struct dw_pcie *pci;
};
struct dw_pcie { struct dw_pcie_rp pp; };
struct irq_data {
    unsigned hwirq;
    struct dw_pcie_rp *data;
    struct irq_chip *chip;
    bool disabled, masked, wake;
};
struct irq_desc {
    struct irq_chip *chip;
    struct dw_pcie_rp *data;
    void (*handle_irq)(struct irq_desc *);
    struct irq_data irq_data;
    unsigned depth, flags;
    bool present, active, physical_masked, active_query;
};
static struct irq_chip dw_pci_msi_bottom_irq_chip __maybe_unused;
static struct irq_chip gic;
#define to_dw_pcie_from_pp(p) ((p)->pci)
static struct dw_pcie_rp *irq_data_get_irq_chip_data(struct irq_data *d) { return d->data; }
static struct irq_chip *irq_desc_get_chip(struct irq_desc *d) { return d->chip; }
static struct dw_pcie_rp *irq_desc_get_handler_data(struct irq_desc *d) { return d->data; }
static unsigned reads, writes, dispatches;
static unsigned flag_changes, disables, synchronizes, enables, physical_masks;
static struct irq_desc parents[MAX_MSI_CTRLS];
static bool pair_closing;
static unsigned expected_parents;
static u32 hardware_mask[MAX_MSI_CTRLS], hardware_status[MAX_MSI_CTRLS];
static u32 dw_pcie_readl_dbi(struct dw_pcie *p, u32 reg)
{
    (void)p; reads++; CHECK(lock_depth, 1); pause_access(true);
    CHECK(reg >= PCIE_MSI_INTR0_STATUS, true);
    unsigned bank = (reg - PCIE_MSI_INTR0_STATUS) / MSI_REG_CTRL_BLOCK_SIZE;
    CHECK(bank < MAX_MSI_CTRLS, true);
    return hardware_status[bank];
}
static void dw_pcie_writel_dbi(struct dw_pcie *p, u32 reg, u32 value)
{
    writes++; CHECK(lock_depth, 1); pause_access(false);
    if (pair_closing) {
        CHECK(disables, expected_parents);
        CHECK(synchronizes, expected_parents);
        CHECK(physical_masks, expected_parents);
        CHECK(p->pp.msi_quiesced, false);
    }
    if ((reg - PCIE_MSI_INTR0_MASK) % MSI_REG_CTRL_BLOCK_SIZE == 0) {
        unsigned bank = (reg - PCIE_MSI_INTR0_MASK) / MSI_REG_CTRL_BLOCK_SIZE;
        CHECK(bank < MAX_MSI_CTRLS, true); hardware_mask[bank] = value;
    } else {
        unsigned bank = (reg - PCIE_MSI_INTR0_STATUS) / MSI_REG_CTRL_BLOCK_SIZE;
        CHECK(bank < MAX_MSI_CTRLS, true); hardware_status[bank] &= ~value;
    }
}
static void dw_pci_bottom_ack(struct irq_data *d);
static void generic_handle_demux_domain_irq(void *domain, unsigned vector)
{
    CHECK(lock_depth, 0); dispatches++;
    struct irq_data data = {.hwirq = vector, .data = domain};
    dw_pci_bottom_ack(&data);
}
/* IRQ core behavior comes from the pinned kernel; only GIC and waits are mocks. */
static struct irq_desc *irq_to_desc(unsigned irq)
{
    if (irq < 40 || irq >= 40 + MAX_MSI_CTRLS || !parents[irq - 40].present)
        return NULL;
    return &parents[irq - 40];
}
static struct irq_data *irq_desc_get_irq_data(struct irq_desc *d) __maybe_unused;
static struct irq_data *irq_desc_get_irq_data(struct irq_desc *d) { return &d->irq_data; }
static bool irqd_irq_disabled(struct irq_data *d) { return d->disabled; }
static bool irqd_irq_masked(struct irq_data *d) { return d->masked; }
static bool irqd_is_wakeup_set(struct irq_data *d) __maybe_unused;
static bool irqd_is_wakeup_set(struct irq_data *d) { return d->wake; }
static void irq_state_set_disabled(struct irq_desc *d) { d->irq_data.disabled = true; }
static void irq_state_set_masked(struct irq_desc *d) { d->irq_data.masked = true; }
static bool irq_settings_disable_unlazy(struct irq_desc *d)
{ return d->flags & IRQ_DISABLE_UNLAZY; }
static void gic_mask(struct irq_data *d)
{ parents[d->hwirq - 40].physical_masked = true; physical_masks++; }
static void gic_eoi(struct irq_data *d)
{
    CHECK(pthread_mutex_lock(&event_lock), 0);
    parents[d->hwirq - 40].active = false;
    CHECK(pthread_cond_broadcast(&event_cv), 0);
    CHECK(pthread_mutex_unlock(&event_lock), 0);
}
static void gic_unmask(struct irq_data *d)
{
    parents[d->hwirq - 40].physical_masked = false;
    gic_eoi(d);
}
static int irq_get_irqchip_state(unsigned irq, unsigned which, bool *active) __maybe_unused;
static int irq_get_irqchip_state(unsigned irq, unsigned which, bool *active)
{
    CHECK(which, IRQCHIP_STATE_ACTIVE);
    struct irq_desc *d = irq_to_desc(irq);
    if (!d || !d->active_query) return -EOPNOTSUPP;
    CHECK(pthread_mutex_lock(&event_lock), 0);
    *active = d->active;
    CHECK(pthread_mutex_unlock(&event_lock), 0);
    return 0;
}
static void irq_set_status_flags(unsigned irq, unsigned flags) __maybe_unused;
static void irq_set_status_flags(unsigned irq, unsigned flags)
{ flag_changes++; irq_to_desc(irq)->flags |= flags; }
static void __disable_irq(struct irq_desc *desc);
static int __disable_irq_nosync(unsigned irq)
{
    CHECK(lock_depth, 0);
    struct irq_desc *d = irq_to_desc(irq);
    CHECK(d != NULL, true);
    disables++; __disable_irq(d);
    return 0;
}
static void synchronize_irq(unsigned irq)
{
    CHECK(lock_depth, 0);
    struct irq_desc *d = irq_to_desc(irq);
    /* GIC has irq_mask but no irq_disable: absent UNLAZY fails here. */
    CHECK(d->physical_masked, true);
    CHECK(pthread_mutex_lock(&event_lock), 0);
    while (d->active) {
        sync_waiting = true;
        CHECK(pthread_cond_broadcast(&event_cv), 0);
        CHECK(pthread_cond_wait(&event_cv, &event_lock), 0);
    }
    CHECK(d->physical_masked, true);
    synchronizes++;
    CHECK(pthread_mutex_unlock(&event_lock), 0);
}
static void enable_irq(unsigned irq) __maybe_unused;
static void enable_irq(unsigned irq)
{
    CHECK(lock_depth, 0);
    struct irq_desc *d = irq_to_desc(irq);
    struct dw_pcie_rp *pp = d->data;
    CHECK(pthread_mutex_lock(&pp->lock), 0);
    CHECK(pp->msi_quiesced, false);
    for (unsigned i = 0; i < pp->num_vectors / 32; i++)
        CHECK(hardware_mask[i], pp->irq_mask[i]);
    CHECK(pthread_mutex_unlock(&pp->lock), 0);
    CHECK(d->depth, 1);
    d->depth--; d->irq_data.disabled = false; d->irq_data.masked = false;
    d->physical_masked = false; enables++;
}

/* ACTUAL IRQ CORE */

/* ACTUAL FUNCTIONS */

static void initialize(struct dw_pcie *pci)
{
    memset(pci, 0, sizeof(*pci));
    CHECK(pthread_mutex_init(&pci->pp.lock, NULL), 0);
    pci->pp.pci = pci; pci->pp.num_vectors = MAX_MSI_IRQS;
    pci->pp.use_imsi_rx = true; pci->pp.irq_domain = &pci->pp;
    pci->pp.msi_irq_chip = &dw_pci_msi_bottom_irq_chip;
    for (unsigned i = 0; i < MAX_MSI_CTRLS; i++) {
        pci->pp.irq_mask[i] = hardware_mask[i] = ~0U;
        hardware_status[i] = 0;
    }
    reads = writes = dispatches = 0;
    flag_changes = disables = synchronizes = enables = physical_masks = 0;
    pause_read = pause_write = reached_pause = release_pause = sync_waiting = false;
    pair_closing = false; contended = 0; expected_parents = MAX_MSI_CTRLS;
    gic.irq_mask = gic_mask; gic.irq_eoi = gic_eoi; gic.irq_unmask = gic_unmask;
    for (unsigned i = 0; i < MAX_MSI_CTRLS; i++) {
        pci->pp.msi_irq[i] = 40 + i;
        parents[i] = (struct irq_desc){
            .chip = &gic, .data = &pci->pp, .handle_irq = dw_chained_msi_isr,
            .irq_data = {.hwirq = 40 + i, .chip = &gic},
            .present = true, .active_query = true,
        };
    }
}

static void test_accesses(void)
{
    struct dw_pcie pci;
    initialize(&pci);
    struct irq_data d = {.hwirq = 3, .data = &pci.pp};
    pci.pp.msi_quiesced = true;
    dw_pci_bottom_unmask(&d);
    CHECK(writes, 0); /* Regression: old bottom callbacks still write DBI. */
    CHECK(pci.pp.irq_mask[0], ~BIT(3));
    for (unsigned closed = 0; closed < 2; closed++) {
        pci.pp.msi_quiesced = closed;
        for (unsigned vector = 0; vector < MAX_MSI_IRQS; vector++) {
            unsigned bank = vector / 32, bit = vector % 32;
            d.hwirq = vector;
            pci.pp.irq_mask[bank] = hardware_mask[bank] = ~0U;
            reads = writes = 0;
            dw_pci_bottom_unmask(&d);
            CHECK(pci.pp.irq_mask[bank], ~BIT(bit));
            CHECK(writes, closed ? 0 : 1);
            CHECK(hardware_mask[bank], closed ? ~0U : ~BIT(bit));
            dw_pci_bottom_mask(&d);
            CHECK(pci.pp.irq_mask[bank], ~0U);
            CHECK(writes, closed ? 0 : 2);
            hardware_status[bank] = BIT(bit);
            dw_pci_bottom_ack(&d);
            CHECK(writes, closed ? 0 : 3);
            CHECK(hardware_status[bank], closed ? BIT(bit) : 0);
            hardware_status[bank] = 0;
        }
        for (unsigned i = 0; i < MAX_MSI_CTRLS; i++) hardware_status[i] = BIT(0) | BIT(31);
        reads = writes = dispatches = 0;
        dw_chained_msi_isr(&parents[0]);
        CHECK(reads, closed ? 0 : MAX_MSI_CTRLS);
        CHECK(dispatches, closed ? 0 : 2 * MAX_MSI_CTRLS);
        CHECK(writes, closed ? 0 : 2 * MAX_MSI_CTRLS);
    }
    CHECK(pthread_mutex_destroy(&pci.pp.lock), 0);
}

#if HAVE_PAIR && TEST_LIFECYCLE
static void rejected(struct dw_pcie *p, int expected)
{
    u32 masks[MAX_MSI_CTRLS];
    struct irq_desc before[MAX_MSI_CTRLS];
    memcpy(masks, p->pp.irq_mask, sizeof(masks));
    memcpy(before, parents, sizeof(before));
    bool closed = p->pp.msi_quiesced;
    CHECK(dw_pcie_msi_quiesce(&p->pp), expected);
    CHECK(memcmp(masks, p->pp.irq_mask, sizeof(masks)), 0);
    CHECK(memcmp(before, parents, sizeof(before)), 0);
    CHECK(p->pp.msi_quiesced, closed);
    CHECK(reads + writes + flag_changes + disables + synchronizes + enables, 0);
}
static void test_rejections(void)
{
    for (unsigned fault = 0; fault < 18; fault++) {
        struct dw_pcie p;
        struct irq_chip no_mask = {0}, no_eoi = gic;
        no_eoi.irq_eoi = NULL;
        initialize(&p);
        int expected = -EOPNOTSUPP;
        switch (fault) {
        case 0: p.pp.use_imsi_rx = false; break;
        case 1: p.pp.irq_domain = NULL; break;
        case 2: p.pp.msi_irq_chip = &gic; break;
        case 3: p.pp.num_vectors = 0; break;
        case 4: p.pp.num_vectors = 31; break;
        case 5: p.pp.num_vectors = 257; break;
        case 6: p.pp.num_vectors = 33; break;
        case 7: p.pp.msi_irq[0] = 0; expected = -EINVAL; break;
        case 8: p.pp.msi_irq[7] = -1; expected = -EINVAL; break;
        case 9: p.pp.msi_irq[7] = 40; expected = -EINVAL; break;
        case 10: parents[7].present = false; expected = -EINVAL; break;
        case 11: parents[7].handle_irq = NULL; break;
        case 12: parents[7].data = NULL; break;
        case 13: parents[7].irq_data.disabled = true; expected = -EBUSY; break;
        case 14: parents[7].irq_data.wake = true; expected = -EBUSY; break;
        case 15: parents[7].active_query = false; break;
        case 16: parents[7].chip = parents[7].irq_data.chip = &no_mask; break;
        case 17: parents[7].chip = parents[7].irq_data.chip = &no_eoi; break;
        }
        rejected(&p, expected);
        CHECK(pthread_mutex_destroy(&p.pp.lock), 0);
    }
    struct dw_pcie p;
    initialize(&p); p.pp.msi_quiesced = true;
    rejected(&p, -EBUSY);
    p.pp.msi_quiesced = false;
    CHECK(dw_pcie_msi_restore(&p.pp), -EINVAL);
    CHECK(reads + writes + flag_changes + disables + synchronizes + enables, 0);
    CHECK(pthread_mutex_destroy(&p.pp.lock), 0);
}
static void test_pairs(void)
{
    for (unsigned banks = 1; banks <= MAX_MSI_CTRLS; banks++) {
        for (unsigned split = 0; split < 2; split++) {
            struct dw_pcie p;
            initialize(&p); p.pp.num_vectors = banks * 32;
            for (unsigned i = (split ? banks : 1); i < MAX_MSI_CTRLS; i++) p.pp.msi_irq[i] = 0;
            expected_parents = split ? banks : 1;
            parents[0].flags = IRQ_DISABLE_UNLAZY; /* Preexisting flag remains. */
            for (unsigned i = 0; i < banks; i++) {
                p.pp.irq_mask[i] = hardware_mask[i] = ~BIT(i);
                hardware_status[i] = BIT(i);
            }
            pair_closing = true;
            CHECK(dw_pcie_msi_quiesce(&p.pp), 0);
            pair_closing = false;
            CHECK(p.pp.msi_quiesced, true);
            CHECK(disables, expected_parents); CHECK(enables, 0);
            CHECK(synchronizes, expected_parents);
            for (unsigned i = 0; i < banks; i++) {
                CHECK(hardware_mask[i], ~0U);
                CHECK(p.pp.irq_mask[i], ~BIT(i));
                CHECK(hardware_status[i], BIT(i));
            }
            unsigned old_writes = writes, old_disables = disables;
            CHECK(dw_pcie_msi_quiesce(&p.pp), -EBUSY);
            CHECK(writes, old_writes); CHECK(disables, old_disables);
            struct irq_data d = {.hwirq = 0, .data = &p.pp};
            dw_pci_bottom_mask(&d); d.hwirq = banks * 32 - 1;
            dw_pci_bottom_unmask(&d); dw_pci_bottom_ack(&d);
            dw_handle_msi_irq(&p.pp);
            CHECK(reads, 0); CHECK(writes, old_writes); CHECK(dispatches, 0);
            CHECK(dw_pcie_msi_restore(&p.pp), 0);
            CHECK(p.pp.msi_quiesced, false); CHECK(enables, expected_parents);
            for (unsigned i = 0; i < banks; i++) CHECK(hardware_mask[i], p.pp.irq_mask[i]);
            for (unsigned i = 0; i < expected_parents; i++) {
                CHECK(parents[i].depth, 0); CHECK(parents[i].physical_masked, false);
                CHECK(parents[i].flags & IRQ_DISABLE_UNLAZY, IRQ_DISABLE_UNLAZY);
            }
            CHECK(dw_pcie_msi_restore(&p.pp), -EINVAL);
            /* Abort/reuse is the same pair, without rebuilding the controller. */
            CHECK(dw_pcie_msi_quiesce(&p.pp), 0);
            CHECK(dw_pcie_msi_restore(&p.pp), 0);
            CHECK(enables, 2 * expected_parents);
            CHECK(pthread_mutex_destroy(&p.pp.lock), 0);
        }
    }
}
static void wait_event(bool *flag)
{
    CHECK(pthread_mutex_lock(&event_lock), 0);
    while (!*flag) CHECK(pthread_cond_wait(&event_cv, &event_lock), 0);
    CHECK(pthread_mutex_unlock(&event_lock), 0);
}
static void release_access(void)
{
    CHECK(pthread_mutex_lock(&event_lock), 0);
    release_pause = true;
    CHECK(pthread_cond_broadcast(&event_cv), 0);
    CHECK(pthread_mutex_unlock(&event_lock), 0);
}
static void *run_handler(void *arg)
{
    struct irq_desc *d = arg;
    /* Model the GIC marking ACTIVE before invoking the chained handler. */
    CHECK(pthread_mutex_lock(&event_lock), 0);
    d->active = true;
    CHECK(pthread_mutex_unlock(&event_lock), 0);
    dw_chained_msi_isr(d);
    return NULL;
}
static void *run_close(void *arg) { CHECK(dw_pcie_msi_quiesce(arg), 0); return NULL; }
static void *run_restore(void *arg) { CHECK(dw_pcie_msi_restore(arg), 0); return NULL; }
static void *run_unmask(void *arg) { dw_pci_bottom_unmask(arg); return NULL; }
static void test_contention(void)
{
    struct dw_pcie p;
    pthread_t irq_thread, close_thread, restore_thread, mask_thread;
    initialize(&p); pause_read = true;
    hardware_status[0] = BIT(3);
    CHECK(pthread_create(&irq_thread, NULL, run_handler, &parents[0]), 0);
    wait_event(&reached_pause);
    CHECK(pthread_create(&close_thread, NULL, run_close, &p.pp), 0);
    wait_event(&sync_waiting);
    /* Parent stays active until its full handler (including dispatch) exits. */
    CHECK(writes, 0); CHECK(synchronizes, 0); CHECK(p.pp.msi_quiesced, false);
    release_access();
    CHECK(pthread_join(irq_thread, NULL), 0); CHECK(pthread_join(close_thread, NULL), 0);
    CHECK(p.pp.msi_quiesced, true); CHECK(dispatches, 1);
    CHECK(reads, MAX_MSI_CTRLS); CHECK(hardware_status[0], 0);
    unsigned old_reads = reads;
    dw_handle_msi_irq(&p.pp); CHECK(reads, old_reads);

    pause_read = false; pause_write = true; reached_pause = release_pause = false;
    CHECK(pthread_create(&restore_thread, NULL, run_restore, &p.pp), 0);
    wait_event(&reached_pause);
    struct irq_data d = {.hwirq = 5, .data = &p.pp};
    CHECK(pthread_create(&mask_thread, NULL, run_unmask, &d), 0);
    CHECK(pthread_mutex_lock(&event_lock), 0);
    while (!contended) CHECK(pthread_cond_wait(&event_cv, &event_lock), 0);
    CHECK(pthread_mutex_unlock(&event_lock), 0);
    CHECK(enables, 0); /* Replay has not released the gate or any parent yet. */
    release_access();
    CHECK(pthread_join(restore_thread, NULL), 0); CHECK(pthread_join(mask_thread, NULL), 0);
    CHECK(p.pp.msi_quiesced, false);
    CHECK(p.pp.irq_mask[0], ~BIT(5)); CHECK(hardware_mask[0], ~BIT(5));
    CHECK(enables, MAX_MSI_CTRLS);
    CHECK(pthread_mutex_destroy(&p.pp.lock), 0);
}
#endif

int main(void)
{
    test_accesses();
#if TEST_LIFECYCLE
    CHECK(HAVE_PAIR, 1);
#if HAVE_PAIR
    test_rejections(); test_pairs(); test_contention();
#endif
#endif
    printf("PASS: %u assertions; actual DWC C, mocked DBI/GIC\n", assertions);
    return 0;
}

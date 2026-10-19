/* Minimal dependencies; wake dispatch and MBI callbacks come from the kernel. */
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>

#define IRQCHIP_SKIP_SET_WAKE (1U << 4)
#define IRQCHIP_SUPPORTS_LEVEL_MSI (1U << 13)
#define MSI_FLAG_LEVEL_CAPABLE (1U << 27)
#define DOMAIN_BUS_PCI_DEVICE_MSI 1
#define DOMAIN_BUS_PCI_DEVICE_MSIX 2
#define DOMAIN_BUS_DEVICE_MSI 3
#define WARN_ON_ONCE(condition) ((void)(condition))

struct irq_data;
struct irq_chip {
    const char *name;
    unsigned int flags;
    int (*irq_set_wake)(struct irq_data *, unsigned int);
    void (*irq_mask)(void);
    void (*irq_unmask)(void);
    void (*irq_eoi)(void);
    void (*irq_set_type)(void);
    void (*irq_set_affinity)(void);
    void (*irq_compose_msi_msg)(void);
};
struct irq_data {
    struct irq_chip *chip;
    struct irq_data *parent_data;
};
struct irq_desc { struct irq_data irq_data; };
struct device { int unused; };
struct irq_domain { int unused; };
struct msi_domain_info { struct irq_chip *chip; int bus_token; unsigned int flags; };
static struct irq_desc descriptor;
static bool domain_valid = true;
static unsigned int callback_count, callback_on;
static int callback_result;
static struct irq_desc *irq_to_desc(unsigned int irq)
{ (void)irq; return &descriptor; }
static struct irq_chip *irq_desc_get_chip(struct irq_desc *desc)
{ return desc->irq_data.chip; }
static bool msi_lib_init_dev_msi_info(struct device *dev, struct irq_domain *domain,
                                    struct irq_domain *parent, struct msi_domain_info *info)
{ (void)dev; (void)domain; (void)parent; (void)info; return domain_valid; }
static void irq_chip_mask_parent(void) { }
static void irq_chip_unmask_parent(void) { }
static void irq_chip_eoi_parent(void) { }
static void irq_chip_set_type_parent(void) { }
static void irq_chip_set_affinity_parent(void) { }
static void mbi_compose_msi_msg(void) { }
static void mbi_compose_mbi_msg(void) { }

/* KERNEL_CALLBACKS */

static int provided_wake(struct irq_data *data, unsigned int on)
{
    (void)data;
    callback_count++;
    callback_on = on;
    return callback_result;
}

static void expect(bool ok, const char *message)
{
    if (!ok) {
        fprintf(stderr, "%s\n", message);
        exit(1);
    }
}

int main(void)
{
    const int tokens[] = {DOMAIN_BUS_PCI_DEVICE_MSI, DOMAIN_BUS_PCI_DEVICE_MSIX,
                          DOMAIN_BUS_DEVICE_MSI};
    struct irq_chip gic_chip = {.flags = IRQCHIP_SKIP_SET_WAKE};
    struct irq_data gic = {.chip = &gic_chip};
    struct irq_data mbi = {.chip = &mbi_irq_chip, .parent_data = &gic};

    for (unsigned int i = 0; i < sizeof(tokens)/sizeof(tokens[0]); i++) {
        struct irq_chip child = {0};
        struct msi_domain_info info = {.chip = &child, .bus_token = tokens[i]};
        descriptor.irq_data = (struct irq_data){.chip = &child, .parent_data = &mbi};
        expect(mbi_init_dev_msi_info(NULL, NULL, NULL, &info), "domain initialization failed");
        int result = set_irq_wake_real(148, 1);
        if (result) fprintf(stderr, "MBI child token %d wake-arm returned %d\n", tokens[i], result);
        expect(result == 0, "wake request must reach the GIC wake capability");
        expect(set_irq_wake_real(148, 0) == 0, "wake disarm must reach GIC");

        gic_chip.flags = 0;
        gic_chip.irq_set_wake = provided_wake;
        callback_count = 0;
        callback_result = -EACCES;
        expect(set_irq_wake_real(148, 1) == -EACCES, "parent errors must propagate");
        expect(callback_count == 1 && callback_on == 1, "parent callback must run once");
        callback_result = 0;
        expect(set_irq_wake_real(148, 0) == 0 && callback_on == 0, "parent disarm must propagate");
        gic_chip.irq_set_wake = NULL;
        expect(set_irq_wake_real(148, 1) == -ENOSYS, "unsupported parent must remain unsupported");
        gic_chip.flags = IRQCHIP_SKIP_SET_WAKE;

        child.irq_set_wake = provided_wake;
        expect(mbi_init_dev_msi_info(NULL, NULL, NULL, &info), "repeat domain initialization failed");
        callback_result = -EBUSY;
        expect(set_irq_wake_real(148, 1) == -EBUSY, "existing child callback must remain authoritative");
    }
    struct irq_chip untouched = {0};
    struct msi_domain_info invalid = {.chip = &untouched, .bus_token = DOMAIN_BUS_PCI_DEVICE_MSI};
    domain_valid = false;
    expect(!mbi_init_dev_msi_info(NULL, NULL, NULL, &invalid), "failed parent init must fail");
    expect(!untouched.irq_set_wake, "failed parent init must not publish wake callback");
    puts("MBI IRQ wake dispatch: MSI/MSI-X/platform, parent rejection and callback preservation pass");
    return 0;
}

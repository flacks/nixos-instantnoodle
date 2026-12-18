/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/* Exercise binding checks and ownership without a controller. */
#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>

struct device { void *of_node; struct { bool wakeirq; } power; };
struct pci_host_bridge { struct { struct device *parent; } dev; };
struct pci_dev { struct device dev; struct pci_host_bridge *bus; };
struct gpio_desc { int error; };
struct ath11k_pci {
    struct pci_dev *pdev;
    struct gpio_desc *wifi_wake_gpio;
    int wifi_wake_irq;
};

enum { GPIOD_IN = 1, IRQ_TYPE_NONE = 0, IRQ_TYPE_EDGE_FALLING = 2 };
static struct device root_controller;
static struct pci_host_bridge bridge;
static struct pci_dev endpoint;
static struct gpio_desc gpio;
static int fault, sets, requests, releases;
#define dev_fwnode(d) (d)
#define IS_ERR(g) ((g)->error)
#define PTR_ERR(g) ((g)->error)
#define pci_find_host_bridge(b) (b)
#define of_device_is_compatible(n,s) ((n) && !strcmp(s, "qcom,pcie-sm8250"))
#define device_property_read_bool(d,s) ((d) == &root_controller && \
    ((!strcmp(s,"oneplus,wifi-d3cold-test") && fault != 3) || \
     (!strcmp(s,"oneplus,wifi-root-d3-test") && fault != 4)))

static struct gpio_desc *devm_fwnode_gpiod_get(struct device *dev, struct device *node,
    const char *name, int mode, const char *label)
{
    assert(dev == &endpoint.dev && node == &root_controller);
    assert(!strcmp(name, "wake") && mode == GPIOD_IN && label);
    return &gpio;
}
static int gpiod_to_irq(struct gpio_desc *g)
{
    assert(g == &gpio);
    return fault == 7 ? -EIO : fault == 8 ? 0 : 271;
}
static unsigned irq_get_trigger_type(int n)
{
    assert(n == 271);
    return fault == 9 ? 1 : fault == 12 ? IRQ_TYPE_EDGE_FALLING : IRQ_TYPE_NONE;
}
static int irq_set_irq_type(int n, int type)
{
    assert(n == 271 && type == IRQ_TYPE_EDGE_FALLING);
    sets++;
    return fault == 10 ? -EIO : 0;
}
static int dev_pm_set_dedicated_wake_irq(struct device *dev, int n)
{
    assert(dev == &endpoint.dev && !dev->power.wakeirq && n == 271 && sets == 1);
    requests++;
    if (fault == 11)
        return -EBUSY;
    dev->power.wakeirq = true;
    return 0;
}
static void dev_pm_clear_wake_irq(struct device *dev)
{
    assert(dev == &endpoint.dev && dev->power.wakeirq);
    dev->power.wakeirq = false;
    releases++;
}

/* ACTUAL FUNCTIONS */

int main(void)
{
    int status[] = {0, -ENODEV, -ENODEV, -ENODEV, -ENODEV, -ENODEV,
                    -EBUSY, -EIO, -ENXIO, -EBUSY, -EIO, -EBUSY, 0};
    for (fault = 0; fault < (int)(sizeof(status)/sizeof(*status)); fault++) {
        struct ath11k_pci ap = {.pdev = &endpoint};
        sets = requests = releases = 0;
        bridge.dev.parent = fault == 1 ? NULL : &root_controller;
        root_controller.of_node = fault == 2 ? NULL : &root_controller;
        endpoint.bus = &bridge;
        endpoint.dev.power.wakeirq = fault == 5;
        gpio.error = fault == 6 ? -EBUSY : 0;
        assert(ath11k_pci_wifi_wake_setup(&ap) == status[fault]);
        if (status[fault]) {
            assert(!ap.wifi_wake_irq && !ap.wifi_wake_gpio);
            assert(sets == (fault >= 10) && requests == (fault == 11));
        } else {
            assert(ap.wifi_wake_irq == 271 && ap.wifi_wake_gpio == &gpio);
            assert(endpoint.dev.power.wakeirq && requests == 1);
            ath11k_pci_wifi_wake_release(&ap);
            assert(!ap.wifi_wake_irq && releases == 1);
        }
        assert(endpoint.dev.power.wakeirq == (fault == 5));
    }
    puts("PASS: 13 IRQ binding, conflicting owner, error and release cases");
}

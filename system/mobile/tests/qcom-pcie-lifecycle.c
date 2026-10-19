/* SPDX-License-Identifier: GPL-2.0 */
/* Host fixtures for actual PCI controller lifecycle callbacks. */
#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

typedef uint32_t u32;
#define GFP_KERNEL 0
#define GPIOD_OUT_HIGH 1
#define ELBI_SYS_CTRL 0
#define ELBI_SYS_CTRL_LT_ENABLE 1U
#define PARF_LTSSM 0
#define LTSSM_EN 256U
#define IS_ERR(p) ((intptr_t)(p) < 0 && (intptr_t)(p) > -4096)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
struct list_head {
	struct list_head *next, *prev;
};
#define INIT_LIST_HEAD(p)        \
	do {                     \
		(p)->next = (p); \
		(p)->prev = (p); \
	} while (0)
#define list_entry(p, t, m) container_of(p, t, m)
#define list_for_each_entry_safe(p, n, h, m)               \
	for (p = list_entry((h)->next, __typeof__(*p), m), \
	    n = list_entry(p->m.next, __typeof__(*p), m);  \
	     &p->m != (h);                                 \
	     p = n, n = list_entry(n->m.next, __typeof__(*n), m))
static void list_add_tail(struct list_head *p, struct list_head *h)
{
	p->prev = h->prev;
	p->next = h;
	h->prev->next = p;
	h->prev = p;
}
static void list_del(struct list_head *p)
{
	p->prev->next = p->next;
	p->next->prev = p->prev;
}
struct device {};
struct device_node {};
struct phy {};
struct gpio_desc {};
struct pci_host_bridge {
	void *bus;
};
struct dw_pcie_rp {
	bool use_imsi_rx;
	int num_vectors, lock;
	struct pci_host_bridge *bridge;
};
struct dw_pcie {
	struct device *dev;
	struct dw_pcie_rp pp;
	void *elbi_base, *dbi_base;
};
struct pci_config_window {
	struct device *parent;
	void *win;
};
#define MSI_DEF_NUM_VECTORS 32
struct qcom_pcie;
struct qcom_pcie_ops {
	void (*ltssm_enable)(struct qcom_pcie *, bool);
};
struct qcom_pcie_cfg {
	bool firmware_managed;
	const struct qcom_pcie_ops *ops;
};
struct qcom_pcie_port {
	struct phy *phy;
	struct list_head perst, list;
};
struct qcom_pcie_perst {
	struct gpio_desc *desc;
	struct list_head list;
};
struct qcom_pcie {
	struct dw_pcie *pci;
	struct pci_host_bridge *bridge;
	const struct qcom_pcie_cfg *cfg;
	struct list_head ports;
	void *debugfs, *parf;
	bool use_pm_opp;
};
struct platform_device {
	struct device dev;
	struct qcom_pcie *data;
};
static struct qcom_pcie *current;
static struct phy phy;
static struct gpio_desc gpio;
static int phy_refs, init_error, perst_error, alloc_failure, allocations;
static void *allocated[8];
static char events[128];
static bool locked, msi_active;
static int action_error, msi_error;
static void (*cleanup)(void *);
static void *cleanup_arg;
static void *dev_get_drvdata(struct device *dev)
{
	return current;
}
static void raw_spin_lock_init(int *lock)
{
	*lock = 0;
}
static int dw_pcie_msi_host_init(struct dw_pcie_rp *pp)
{
	if (msi_error)
		return msi_error;
	assert(!msi_active);
	msi_active = true;
	return 0;
}
static void dw_pcie_free_msi(struct dw_pcie_rp *pp)
{
	assert(msi_active);
	msi_active = false;
}
static void dw_pcie_msi_init(struct dw_pcie_rp *pp)
{
	assert(msi_active);
}
static int devm_add_action_or_reset(struct device *dev, void (*fn)(void *),
				    void *arg)
{
	if (action_error) {
		fn(arg);
		return action_error;
	}
	assert(!cleanup);
	cleanup = fn;
	cleanup_arg = arg;
	return 0;
}
static void devm_release_action(struct device *dev, void (*fn)(void *),
				void *arg)
{
	assert(cleanup == fn && cleanup_arg == arg);
	fn(arg);
	cleanup = NULL;
	cleanup_arg = NULL;
}

static void event(char c)
{
	size_t n = strlen(events);
	assert(n + 1 < sizeof(events));
	events[n] = c;
	events[n + 1] = 0;
}
static struct qcom_pcie *to_qcom_pcie(struct dw_pcie *pci)
{
	return current;
}
static struct qcom_pcie *platform_get_drvdata(struct platform_device *pdev)
{
	return pdev->data;
}
static void *devm_kzalloc(struct device *dev, size_t size, int flags)
{
	allocations++;
	if (allocations == alloc_failure)
		return NULL;
	assert(allocations <= 8);
	return allocated[allocations - 1] = calloc(1, size);
}
static struct phy *devm_of_phy_get(struct device *dev, struct device_node *node,
				   void *name)
{
	return &phy;
}
static struct phy *devm_phy_optional_get(struct device *dev, const char *name)
{
	return &phy;
}
static struct gpio_desc *devm_gpiod_get_optional(struct device *dev,
						 const char *name, int flags)
{
	return &gpio;
}
static int phy_init(struct phy *p)
{
	if (init_error)
		return init_error;
	phy_refs++;
	return 0;
}
static void phy_exit(struct phy *p)
{
	assert(phy_refs > 0);
	phy_refs--;
	event('Y');
}
static int qcom_pcie_parse_perst(struct qcom_pcie *pcie,
				 struct qcom_pcie_port *port,
				 struct device_node *np)
{
	return perst_error;
}
static void debugfs_remove_recursive(void *p)
{
	assert(!locked);
	event('D');
}
static void pci_lock_rescan_remove(void)
{
	assert(!locked);
	locked = true;
	event('L');
}
static void pci_unlock_rescan_remove(void)
{
	assert(locked);
	locked = false;
	event('U');
}
static void pci_stop_root_bus(void *bus)
{
	assert(locked && bus);
	event('S');
}
static void pci_remove_root_bus(void *bus)
{
	assert(locked && bus);
	event('R');
}
static void dw_pcie_host_deinit(struct dw_pcie_rp *pp)
{
	assert(locked);
	event('H');
}
static void pci_pwrctrl_destroy_devices(struct device *dev)
{
	assert(!locked);
	event('P');
}
static int dev_pm_opp_set_opp(struct device *dev, void *opp)
{
	assert(!opp);
	event('O');
	return 0;
}
static int pm_runtime_put_sync(struct device *dev)
{
	assert(!locked && !msi_active);
	event('M');
	return 0;
}
static void pm_runtime_disable(struct device *dev)
{
	event('X');
}
static u32 readl(void *p)
{
	assert(p);
	return *(u32 *)p;
}
static void writel(u32 val, void *p)
{
	assert(p);
	*(u32 *)p = val;
}
#define dev_err(...) \
	do {         \
	} while (0)

/* DRIVER FUNCTIONS */

static void reset(struct qcom_pcie *pcie)
{
	assert(!phy_refs && !locked && !msi_active && !cleanup);
	for (unsigned int i = 0; i < 8; i++) {
		free(allocated[i]);
		allocated[i] = NULL;
	}
	allocations = alloc_failure = init_error = perst_error = 0;
	action_error = msi_error = 0;
	events[0] = 0;
	INIT_LIST_HEAD(&pcie->ports);
}
int main(void)
{
	struct qcom_pcie_cfg cfg = {};
	struct device dev;
	struct dw_pcie pci = { .dev = &dev };
	struct pci_host_bridge bridge = { .bus = &dev };
	struct qcom_pcie pcie = { .pci = &pci, .bridge = &bridge, .cfg = &cfg };
	struct platform_device pdev = { .data = &pcie };
	struct pci_config_window ecam = { .parent = &pdev.dev, .win = &dev };
	struct qcom_pcie_ops ops = { .ltssm_enable =
					     qcom_pcie_2_3_2_ltssm_enable };
	u32 reg;
	current = &pcie;
	reset(&pcie);
	/* PERST and allocation failures must never leak a PHY initialization. */
	perst_error = -EIO;
	assert(qcom_pcie_parse_port(&pcie, NULL) == -EIO);
	assert(!phy_refs && pcie.ports.next == &pcie.ports);
	reset(&pcie);
	for (int fail = 1; fail <= 2; fail++) {
		alloc_failure = fail;
		assert(qcom_pcie_parse_legacy_binding(&pcie) == -ENOMEM);
		assert(!phy_refs && pcie.ports.next == &pcie.ports);
		reset(&pcie);
	}
	init_error = -EIO;
	assert(qcom_pcie_parse_port(&pcie, NULL) == -EIO);
	assert(!phy_refs && pcie.ports.next == &pcie.ports);
	reset(&pcie);
	init_error = -EIO;
	assert(qcom_pcie_parse_legacy_binding(&pcie) == -EIO);
	assert(!phy_refs && pcie.ports.next == &pcie.ports);
	reset(&pcie);
	/* Remove all child/PHY owners before dropping the PM reference. */
	assert(!qcom_pcie_parse_port(&pcie, NULL));
	assert(!qcom_pcie_parse_legacy_binding(&pcie));
	pcie.use_pm_opp = true;
	qcom_pcie_remove(&pdev);
	assert(!strcmp(events, "DLHUPYYOMX"));
	assert(!phy_refs && pcie.ports.next == &pcie.ports);
	reset(&pcie);
	pcie.use_pm_opp = false;
	qcom_pcie_remove(&pdev);
	assert(!strcmp(events, "DLHUPMX"));
	reset(&pcie);
	/* Firmware owns its resources, but PCI consumers still need removing. */
	cfg.firmware_managed = true;
	pcie.pci = NULL;
	assert(!qcom_pcie_ecam_host_init(&ecam));
	assert(msi_active && cleanup && pcie.pci);
	qcom_pcie_remove(&pdev);
	assert(!strcmp(events, "DLSRUMX"));
	reset(&pcie);
	/* Failed MSI allocation/action setup must not retain a cleanup owner. */
	pcie.pci = NULL;
	action_error = -ENOMEM;
	assert(qcom_pcie_ecam_host_init(&ecam) == -ENOMEM);
	assert(!pcie.pci && !msi_active && !cleanup);
	reset(&pcie);
	msi_error = -EIO;
	assert(qcom_pcie_ecam_host_init(&ecam) == -EIO);
	assert(!pcie.pci && !msi_active && !cleanup);
	reset(&pcie);
	pcie.pci = &pci;
	cfg.firmware_managed = false;
	/* Both link controls preserve unrelated register bits. */
	pci.elbi_base = &reg;
	pcie.parf = &reg;
	reg = 0xf0f0;
	qcom_pcie_2_1_0_ltssm_enable(&pcie, true);
	assert(reg == (0xf0f0 | ELBI_SYS_CTRL_LT_ENABLE));
	qcom_pcie_2_1_0_ltssm_enable(&pcie, false);
	assert(reg == 0xf0f0);
	qcom_pcie_2_3_2_ltssm_enable(&pcie, true);
	assert(reg == (0xf0f0 | LTSSM_EN));
	cfg.ops = &ops;
	qcom_pcie_stop_link(&pci);
	assert(reg == 0xf0f0);
	reset(&pcie);
	puts("14 lifecycle scenarios passed");
	return 0;
}

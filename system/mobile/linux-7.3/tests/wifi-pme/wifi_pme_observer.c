// SPDX-License-Identifier: GPL-2.0-only
/* Temporary OnePlus 8 recorder. Sample only the retained RC0 root port. */
#include <linux/device.h>
#include <linux/irq.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/property.h>
#include <linux/suspend.h>
#include <linux/timekeeping.h>
#include <linux/tracepoint.h>
#include <trace/events/power.h>

static struct pci_dev *root, *wifi;
static unsigned int root_irq;
static struct tracepoint *pm_start;

enum boundary { BASELINE, EP_SLEEP, RP_SLEEP, RP_WAKE, EP_WAKE, IGNORE };

struct sample {
	u64 start, end;
	u32 first, last;
	u16 root_control, link, link_control, pm;
	int state, endpoint, rc, phase;
	bool armed, enabled, valid;
};

static struct sample samples[10];
static atomic_t taken = ATOMIC_INIT(0);

/* Keep root status on both sides of the other reads. A change within
 * the sample is meaningful. Never acknowledge a status bit here.
 */
static int snapshot(enum boundary phase)
{
	struct irq_data *irq;
	struct sample *s;
	int i, rc;

	i = atomic_inc_return(&taken) - 1;
	if (i >= ARRAY_SIZE(samples))
		return -ENOSPC;
	s = &samples[i];
	s->phase = phase;
	s->start = ktime_get_boot_fast_ns();
	s->state = root->current_state;
	s->endpoint = wifi->current_state;
	rc = -ENODEV;
	if (pci_dev_is_disconnected(root) || pci_dev_is_disconnected(wifi) ||
	    s->state == PCI_D3cold || root->bus->self ||
	    wifi->bus->self != root)
		goto out;
	irq = irq_get_irq_data(root->irq);
	if (!irq)
		goto out;
	s->armed = irqd_is_wakeup_armed(irq);
	s->enabled = irqd_is_wakeup_set(irq);

	rc = pcie_capability_read_dword(root, PCI_EXP_RTSTA, &s->first);
	if (rc || s->first == U32_MAX) {
		rc = -EIO;
		goto out;
	}
	rc = pcie_capability_read_word(root, PCI_EXP_RTCTL, &s->root_control);
	if (!rc)
		rc = pcie_capability_read_word(root, PCI_EXP_LNKSTA, &s->link);
	if (!rc)
		rc = pcie_capability_read_word(root, PCI_EXP_LNKCTL, &s->link_control);
	if (!rc)
		rc = pci_read_config_word(root, root->pm_cap + PCI_PM_CTRL, &s->pm);
	if (!rc)
		rc = pcie_capability_read_dword(root, PCI_EXP_RTSTA, &s->last);
	if (rc || s->last == U32_MAX || s->root_control == U16_MAX ||
	    s->link == U16_MAX || s->link_control == U16_MAX || s->pm == U16_MAX)
		rc = -EIO;
out:
	s->rc = rc;
	s->end = ktime_get_boot_fast_ns();
	smp_store_release(&s->valid, true);
	return rc;
}

static enum boundary select_boundary(struct device *dev, const char *ops, int event)
{
	if (dev != &root->dev && dev != &wifi->dev)
		return IGNORE;
	if (!ops || strcmp(ops, "noirq bus ") ||
	    pm_suspend_target_state != PM_SUSPEND_TO_IDLE ||
	    !device_may_wakeup(&wifi->dev))
		return IGNORE;
	if (event == PM_EVENT_SUSPEND)
		return dev == &root->dev ? RP_SLEEP : EP_SLEEP;
	if (event == PM_EVENT_RESUME)
		return dev == &root->dev ? RP_WAKE : EP_WAKE;
	return IGNORE;
}

/* The host resumes before its root port. RP_WAKE runs before PCI
 * restoration and pcie_pme_root_status_cleanup(), EP_WAKE after both.
 */
static void observe(void *unused, struct device *dev, const char *ops, int event)
{
	enum boundary phase = select_boundary(dev, ops, event);

	if (phase != IGNORE)
		snapshot(phase);
}

static void find_start(struct tracepoint *tp, void *unused)
{
	if (!strcmp(tp->name, "device_pm_callback_start"))
		pm_start = tp;
}

static int report(char *buf, const struct kernel_param *kp)
{
	int count = atomic_read(&taken);
	int n, i;

	n = scnprintf(buf, PAGE_SIZE, "irq=%u count=%d\n", root_irq, count);
	for (i = 0; i < min_t(int, count, ARRAY_SIZE(samples)); i++) {
		struct sample *s = &samples[i];

		if (!smp_load_acquire(&s->valid))
			return -EAGAIN;
		n += scnprintf(buf + n, PAGE_SIZE - n,
			       "phase=%d start=%llu end=%llu rc=%d root=%d ep=%d "
			       "enabled=%d armed=%d first=%08x rtctl=%04x link=%04x "
			       "lnkctl=%04x pm=%04x last=%08x\n",
			       s->phase, s->start, s->end, s->rc, s->state,
			       s->endpoint, s->enabled, s->armed, s->first,
			       s->root_control, s->link, s->link_control, s->pm, s->last);
	}
	return n;
}

static const struct kernel_param_ops results_ops = { .get = report };
module_param_cb(results, &results_ops, NULL, 0400);

static void put_devices(void)
{
	pci_dev_put(wifi);
	pci_dev_put(root);
}

static int __init observer_init(void)
{
	int ret = -ENODEV;

	check_trace_callback_type_device_pm_callback_start(observe);
	root = pci_get_domain_bus_and_slot(0, 0, 0);
	wifi = pci_get_domain_bus_and_slot(0, 1, 0);
	if (!root || !wifi || wifi->bus->self != root ||
	    root->vendor != PCI_VENDOR_ID_QCOM || root->device != 0x010b ||
	    wifi->vendor != PCI_VENDOR_ID_QCOM || wifi->device != 0x1101 ||
	    !root->pm_cap || !root->irq || !pci_is_pcie(root) ||
	    pci_pcie_type(root) != PCI_EXP_TYPE_ROOT_PORT ||
	    !wifi->dev.driver || strcmp(wifi->dev.driver->name, "ath11k_pci") ||
	    !device_property_present(&wifi->dev, "oneplus,strict-s2idle-suspend") ||
	    root->current_state != PCI_D0 || wifi->current_state != PCI_D0 ||
	    device_may_wakeup(&wifi->dev))
		goto fail;
	for_each_kernel_tracepoint(find_start, NULL);
	if (!pm_start)
		goto fail;
	root_irq = root->irq;
	ret = snapshot(BASELINE);
	if (!ret)
		ret = tracepoint_probe_register(pm_start, observe, NULL);
	if (!ret)
		return 0;
fail:
	put_devices();
	return ret;
}

static void __exit observer_exit(void)
{
	tracepoint_probe_unregister(pm_start, observe, NULL);
	tracepoint_synchronize_unregister();
	put_devices();
}
module_init(observer_init);
module_exit(observer_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 QCA6390 read-only PCIe root wake samples");

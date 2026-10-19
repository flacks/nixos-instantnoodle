// SPDX-License-Identifier: GPL-2.0
#include "kernel-shim.h"

enum failure {
	OK, GPIO_GET, GPIO_READ, GPIO_IRQ, IRQ_TYPE, POLICY, WAKE_IRQ, ACTION,
	OBSERVER_ALLOC, OBSERVER_ADD, OBSERVER_DETACH,
};
static struct {
	enum failure failure;
	struct device_node node;
	struct device_driver driver;
	struct platform_device pdev;
	struct gpio_desc gpio;
	struct wakeup_source source, existing_source;
	struct wake_irq irq, existing_irq;
	struct platform_device *observer;
	struct irq_data irq_data;
	bool board, node_present, compatible, device_present;
	bool sleep_locked, device_locked, gpio_owned, irq_owned;
	bool observer_registered;
	bool gpio_locked, noirq_callback, irq_missing;
	unsigned int refs, node_refs, type, cleanup_calls, source_creates;
	unsigned int raw_reads, observers_freed;
	int raw;
	void (*irq_hook)(void);
	void (*action)(void *);
	void *action_data;
} f;

static void require_device(struct device *dev)
{
	assert(dev == &f.pdev.dev && f.device_locked);
}

static unsigned int lock_system_sleep(void)
{
	assert(!f.sleep_locked && !f.device_locked);
	f.sleep_locked = true;
	return 123;
}
static void unlock_system_sleep(unsigned int flags)
{
	assert(flags == 123 && f.sleep_locked && !f.device_locked);
	f.sleep_locked = false;
}
static void device_lock(struct device *dev)
{
	assert(dev == &f.pdev.dev && !f.device_locked && f.sleep_locked);
	f.device_locked = true;
}
static void device_unlock(struct device *dev)
{
	require_device(dev);
	f.device_locked = false;
}
static bool of_machine_is_compatible(const char *name)
{
	assert(!strcmp(name, "oneplus,instantnoodle"));
	return f.board;
}
static struct device_node *of_find_node_by_path(const char *path)
{
	assert(!strcmp(path, "/soc@0/pcie@1c10000"));
	if (!f.node_present)
		return NULL;
	f.node_refs++;
	return &f.node;
}
static bool of_device_is_compatible(const struct device_node *node, const char *name)
{
	assert(node == &f.node && !strcmp(name, "qcom,pcie-sm8250"));
	return f.compatible;
}
static struct platform_device *of_find_device_by_node(struct device_node *node)
{
	assert(node == &f.node);
	if (!f.device_present)
		return NULL;
	f.refs++;
	return &f.pdev;
}
static void of_node_put(struct device_node *node)
{
	assert(node == &f.node && f.node_refs == 1);
	f.node_refs--;
}
static void put_device(struct device *dev)
{
	assert(dev == &f.pdev.dev && f.refs == 1 && !f.device_locked);
	f.refs--;
}
static struct gpio_desc *gpiod_get(struct device *dev, const char *name, int flags)
{
	require_device(dev);
	assert(f.sleep_locked && !strcmp(name, "wake") && flags == GPIOD_IN);
	assert(!f.gpio_owned);
	if (f.failure == GPIO_GET)
		return ERR_PTR(-EBUSY);
	f.gpio_owned = true;
	return &f.gpio;
}
static void gpiod_put(struct gpio_desc *gpio)
{
	require_device(&f.pdev.dev);
	assert(gpio == &f.gpio && f.gpio_owned && !f.irq_owned);
	assert(f.gpio_locked);
	f.gpio_owned = false;
}
static int gpiod_get_raw_value_cansleep(const struct gpio_desc *gpio)
{
	assert(gpio == &f.gpio && f.gpio_owned);
	assert(!f.noirq_callback && (f.device_locked || f.gpio_locked));
	f.raw_reads++;
	return f.failure == GPIO_READ ? -EIO : f.raw;
}
static int gpiod_to_irq(const struct gpio_desc *gpio)
{
	assert(gpio == &f.gpio && f.gpio_owned);
	return f.failure == GPIO_IRQ ? -ENXIO : 321;
}
static unsigned int irq_get_trigger_type(unsigned int irq)
{
	assert(irq == 321);
	return f.type;
}
static int irq_set_irq_type(unsigned int irq, unsigned int type)
{
	assert(irq == 321 && f.gpio_owned && !f.irq_owned);
	if (f.failure == IRQ_TYPE && type == IRQ_TYPE_EDGE_FALLING)
		return -EINVAL;
	f.type = type;
	return 0;
}
static bool device_can_wakeup(struct device *dev) { return dev->power.can_wakeup; }
static bool device_may_wakeup(struct device *dev)
{
	return dev->power.can_wakeup && dev->power.wakeup;
}
static void device_set_wakeup_capable(struct device *dev, bool enabled)
{
	require_device(dev);
	/* The API requires disabling an owned source before removing capability. */
	assert(enabled || !dev->power.wakeup);
	dev->power.can_wakeup = enabled;
}
static int device_init_wakeup(struct device *dev, bool enabled)
{
	require_device(dev);
	if (!enabled) {
		assert(!f.irq_owned);
		dev->power.wakeup = NULL;
		device_set_wakeup_capable(dev, false);
		return 0;
	}
	device_set_wakeup_capable(dev, true);
	f.source_creates++;
	if (f.failure == POLICY)
		return -ENOMEM; /* Capability has already changed. */
	if (dev->power.wakeup)
		return -EEXIST;
	dev->power.wakeup = &f.source;
	return 0;
}
static int dev_pm_set_dedicated_wake_irq(struct device *dev, int irq)
{
	require_device(dev);
	assert(f.sleep_locked && irq == 321 && f.gpio_owned);
	assert(f.type == IRQ_TYPE_EDGE_FALLING && device_may_wakeup(dev));
	assert(!dev->power.wakeirq && !f.irq_owned);
	if (f.failure == WAKE_IRQ)
		return -EBUSY;
	f.irq_owned = true;
	dev->power.wakeirq = &f.irq;
	return 0;
}
static void dev_pm_clear_wake_irq(struct device *dev)
{
	require_device(dev);
	assert(f.irq_owned && dev->power.wakeirq == &f.irq);
	f.irq_owned = false;
	dev->power.wakeirq = NULL;
	f.cleanup_calls++;
}
static int devm_add_action_or_reset(struct device *dev, void (*action)(void *), void *data)
{
	require_device(dev);
	assert(!f.action && f.irq_owned);
	if (f.failure == ACTION) {
		action(data);
		return -ENOMEM;
	}
	f.action = action;
	f.action_data = data;
	return 0;
}
static void devm_release_action(struct device *dev, void (*action)(void *), void *data)
{
	require_device(dev);
	assert(f.action == action && f.action_data == data);
	f.action = NULL;
	action(data);
}

static void mutex_init(struct mutex *lock) { lock->locked = false; }
static void mutex_lock(struct mutex *lock)
{
	assert(!lock->locked && !f.noirq_callback);
	lock->locked = f.gpio_locked = true;
}
static void mutex_unlock(struct mutex *lock)
{
	assert(lock->locked && f.gpio_locked);
	lock->locked = f.gpio_locked = false;
}
static struct platform_device *platform_device_alloc(const char *name, int id)
{
	assert(f.sleep_locked && !f.device_locked && !f.observer);
	assert(!strcmp(name, "oneplus8-pcie-wake-observer") && id == PLATFORM_DEVID_NONE);
	if (f.failure == OBSERVER_ALLOC)
		return NULL;
	f.observer = calloc(1, sizeof(*f.observer));
	assert(f.observer);
	return f.observer;
}
static int platform_device_add(struct platform_device *dev)
{
	assert(f.sleep_locked && !f.device_locked && dev == f.observer);
	assert(dev->dev.parent == &f.pdev.dev && dev->dev.type && dev->dev.type->pm);
	assert(dev->dev.driver_data && !dev->dev.driver);
	if (f.failure == OBSERVER_ADD)
		return -EIO;
	f.refs++;
	f.observer_registered = true;
	if (f.failure == OBSERVER_DETACH) {
		f.device_locked = true;
		devm_release_action(&f.pdev.dev, f.action, f.action_data);
		f.device_locked = false;
	}
	return 0;
}
static void platform_device_put(struct platform_device *dev)
{
	assert(f.sleep_locked && !f.device_locked && dev == f.observer);
	assert(!f.observer_registered);
	free(dev);
	f.observer = NULL;
	f.observers_freed++;
}
static void platform_device_unregister(struct platform_device *dev)
{
	assert(f.sleep_locked && !f.device_locked && dev == f.observer);
	assert(f.observer_registered && f.refs == 2);
	f.observer_registered = false;
	f.refs--;
	platform_device_put(dev);
}
static struct irq_data *irq_get_irq_data(unsigned int irq)
{
	assert(irq == 321 && f.noirq_callback);
	if (f.irq_hook)
		f.irq_hook();
	return f.irq_missing ? NULL : &f.irq_data;
}
static unsigned int irqd_get_trigger_type(struct irq_data *data)
{
	assert(data == &f.irq_data);
	return f.type;
}

#include "probe.c"

static void reset(bool capable, bool enabled)
{
	memset(&f, 0, sizeof(f));
	f.board = f.node_present = f.compatible = f.device_present = true;
	f.driver.name = "qcom-pcie";
	f.pdev.dev.driver = &f.driver;
	f.pdev.dev.of_node = &f.node;
	f.pdev.dev.power.can_wakeup = capable;
	if (enabled)
		f.pdev.dev.power.wakeup = &f.existing_source;
	f.raw = 1;
	f.type = IRQ_TYPE_EDGE_RISING;
}
static void restored(bool capable, bool enabled)
{
	assert(!f.sleep_locked && !f.device_locked && !f.gpio_owned && !f.irq_owned);
	assert(!f.action && !f.node_refs && !f.refs);
	assert(!f.observer_registered && !f.observer && !f.gpio_locked);
	assert(f.type == IRQ_TYPE_EDGE_RISING);
	assert(f.pdev.dev.power.can_wakeup == capable);
	assert(f.pdev.dev.power.wakeup == (enabled ? &f.existing_source : NULL));
}

static void mark_detached(void) { WRITE_ONCE(attached, false); }

static int call_noirq(int (*callback)(struct device *dev))
{
	unsigned int reads = f.raw_reads;
	int ret;

	f.noirq_callback = true;
	ret = callback(&f.observer->dev);
	f.noirq_callback = false;
	assert(f.raw_reads == reads && !f.gpio_locked);
	return ret;
}

static unsigned int test_snapshots(void)
{
	const struct dev_pm_ops *pm;
	unsigned int flags, reads, cases = 0;

	/* Zero prepare result and recorded phase counts make skipped work visible. */
	reset(false, false);
	assert(probe_load() == 0);
	pm = f.observer->dev.type->pm;
	assert(pm->prepare(&f.observer->dev) == 0);
	f.raw = 0;
	assert(pm->suspend_late(&f.observer->dev) == 0 && levels[0] == 0);
	f.irq_data.flags = 3;
	assert(call_noirq(pm->suspend_noirq) == 0);
	assert(irq_states[0] == 3 && irq_types[0] == IRQ_TYPE_EDGE_FALLING);
	/* A handled wake can clear ARMED before the pre-disarm resume snapshot. */
	f.irq_data.flags = 13;
	assert(call_noirq(pm->resume_noirq) == 0 && irq_states[1] == 13);
	f.raw = 1;
	assert(pm->resume_early(&f.observer->dev) == 0 && levels[1] == 1);
	for (flags = 0; flags < 4; flags++)
		assert(phase_counts[flags] == 1);
	assert(f.irq_owned && f.gpio_owned && attached);
	probe_unload();
	restored(false, false);
	cases++;

	/* Report every software flag combination; never silently repair arming. */
	for (flags = 0; flags < 16; flags++) {
		reset(false, false);
		assert(probe_load() == 0);
		pm = f.observer->dev.type->pm;
		f.irq_data.flags = flags;
		assert(call_noirq(pm->suspend_noirq) == 0);
		assert(call_noirq(pm->resume_noirq) == 0);
		assert(irq_states[0] == (int)flags && irq_states[1] == (int)flags);
		assert(phase_counts[1] == 1 && phase_counts[2] == 1);
		probe_unload();
		restored(false, false);
		cases++;
	}
	reset(false, false);
	assert(probe_load() == 0);
	pm = f.observer->dev.type->pm;
	f.irq_missing = true;
	assert(call_noirq(pm->suspend_noirq) == 0);
	assert(irq_states[0] == -ENODEV && irq_types[0] == -ENODEV);
	probe_unload();
	restored(false, false);
	cases++;

	reset(false, false);
	assert(probe_load() == 0);
	pm = f.observer->dev.type->pm;
	f.failure = GPIO_READ;
	assert(pm->suspend_late(&f.observer->dev) == 0 && levels[0] == -EIO);
	assert(pm->resume_early(&f.observer->dev) == 0 && levels[1] == -EIO);
	probe_unload();
	restored(false, false);
	cases++;

	/* A parent detach during sampling must not publish a valid old snapshot. */
	reset(false, false);
	assert(probe_load() == 0);
	pm = f.observer->dev.type->pm;
	f.irq_data.flags = 3;
	f.irq_hook = mark_detached;
	assert(call_noirq(pm->suspend_noirq) == 0);
	assert(irq_states[0] == -ENODEV && irq_types[0] == -ENODEV);
	probe_unload();
	restored(false, false);
	cases++;

	/* Registered child remains harmless after parent unbind and fresh resources. */
	reset(false, false);
	assert(probe_load() == 0);
	pm = f.observer->dev.type->pm;
	f.device_locked = true;
	devm_release_action(&f.pdev.dev, f.action, f.action_data);
	f.device_locked = false;
	reads = f.raw_reads;
	f.pdev.dev.power.wakeirq = &f.existing_irq;
	f.pdev.dev.power.can_wakeup = true;
	f.pdev.dev.power.wakeup = &f.existing_source;
	assert(pm->suspend_late(&f.observer->dev) == 0 && levels[0] == -ENODEV);
	assert(call_noirq(pm->suspend_noirq) == 0 && irq_states[0] == -ENODEV);
	assert(call_noirq(pm->resume_noirq) == 0 && irq_states[1] == -ENODEV);
	assert(pm->resume_early(&f.observer->dev) == 0 && levels[1] == -ENODEV);
	assert(f.raw_reads == reads);
	probe_unload();
	assert(f.pdev.dev.power.wakeirq == &f.existing_irq && f.cleanup_calls == 1);
	restored(true, true);
	cases++;
	return cases;
}
int main(void)
{
	unsigned int policy, failure, cases = 0;
	bool capable, enabled;

	for (policy = 0; policy < 3; policy++) {
		capable = policy > 0;
		enabled = policy == 2;
		reset(capable, enabled);
		assert(probe_load() == 0);
		assert(f.observer_registered);
		assert(f.irq_owned && f.gpio_owned && f.action && f.refs == 2);
		assert(attached && wake_irq == 321);
		assert(f.source_creates == (enabled ? 0 : 1));
		probe_unload();
		restored(capable, enabled);
		assert(!attached && wake_irq == -1 && f.cleanup_calls == 1);
		cases++;
		for (failure = GPIO_GET; failure <= OBSERVER_ADD; failure++) {
			if (failure == POLICY && enabled)
				continue;
			reset(capable, enabled);
			f.failure = failure;
			assert(probe_load() < 0);
			restored(capable, enabled);
			assert(!attached && wake_irq == -1);
			cases++;
		}
	}
	for (failure = 0; failure < 8; failure++) {
		reset(false, false);
		switch (failure) {
		case 0: f.board = false; break;
		case 1: f.node_present = false; break;
		case 2: f.compatible = false; break;
		case 3: f.device_present = false; break;
		case 4: f.pdev.dev.driver = NULL; break;
		case 5: f.driver.name = "unexpected-controller"; break;
		case 6: f.pdev.dev.power.wakeirq = &f.existing_irq; break;
		case 7: f.raw = 0; break;
		}
		assert(probe_load() < 0);
		restored(false, false);
		assert(!f.cleanup_calls && !f.source_creates);
		if (failure == 6)
			assert(f.pdev.dev.power.wakeirq == &f.existing_irq);
		cases++;
	}
	/* An unconfigured mapping has no valid prior trigger to restore. */
	reset(false, false);
	f.type = IRQ_TYPE_NONE;
	assert(probe_load() == 0);
	probe_unload();
	assert(f.type == IRQ_TYPE_EDGE_FALLING && !f.irq_owned && !f.gpio_owned);
	assert(!f.action && !f.refs && !f.node_refs);
	cases++;
	reset(false, false);
	f.type = IRQ_TYPE_EDGE_FALLING;
	assert(probe_load() == 0);
	probe_unload();
	assert(f.type == IRQ_TYPE_EDGE_FALLING && !f.irq_owned && !f.gpio_owned);
	assert(!f.action && !f.refs && !f.node_refs);
	cases++;
	/* Simulate controller unbind, then a fresh driver's resources before unload. */
	reset(false, false);
	assert(probe_load() == 0);
	f.device_locked = true;
	devm_release_action(&f.pdev.dev, f.action, f.action_data);
	f.device_locked = false;
	assert(!attached && wake_irq == -1 && f.refs == 2);
	f.pdev.dev.power.wakeirq = &f.existing_irq;
	f.pdev.dev.power.can_wakeup = true;
	f.pdev.dev.power.wakeup = &f.existing_source;
	probe_unload();
	assert(f.pdev.dev.power.wakeirq == &f.existing_irq);
	restored(true, true);
	assert(f.cleanup_calls == 1);
	cases++;
	/* Parent detach during observer registration must unwind both references. */
	reset(false, false);
	f.failure = OBSERVER_DETACH;
	assert(probe_load() == -ENODEV);
	restored(false, false);
	assert(f.cleanup_calls == 1 && f.observers_freed == 1);
	cases++;
	cases += test_snapshots();
	printf("PCIe wake lifecycle: %u cases passed\n", cases);
	return 0;
}

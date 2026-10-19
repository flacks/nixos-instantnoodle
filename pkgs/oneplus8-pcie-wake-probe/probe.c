// SPDX-License-Identifier: GPL-2.0
#include <linux/device.h>
#include <linux/err.h>
#include <linux/gpio/consumer.h>
#include <linux/irq.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/pm.h>
#include <linux/pm_wakeup.h>
#include <linux/pm_wakeirq.h>
#include <linux/string.h>
#include <linux/suspend.h>

/* Development-only adapter; the controller and all its clients stay bound. */
struct pcie_wake_context {
	struct device *dev;
	struct gpio_desc *gpio;
	struct platform_device *observer;
	struct mutex gpio_lock;
	int irq;
	unsigned int original_type;
	bool original_capable;
	bool policy_owned;
	bool irq_owned;
	bool type_changed;
	bool action_registered;
	int restore_error;
};

static struct pcie_wake_context context;
static bool attached;
module_param(attached, bool, 0444);
MODULE_PARM_DESC(attached, "Dedicated wake IRQ is attached to PCIe2");
static int wake_irq = -1;
module_param(wake_irq, int, 0444);
MODULE_PARM_DESC(wake_irq, "Linux wake IRQ number, or -1 when detached");

static int levels[2] = { -ENODATA, -ENODATA };
module_param_array(levels, int, NULL, 0444);
MODULE_PARM_DESC(levels, "Raw input at suspend_late,resume_early; negative means error");
static int irq_states[2] = { -ENODATA, -ENODATA };
module_param_array(irq_states, int, NULL, 0444);
MODULE_PARM_DESC(irq_states, "suspend_noirq,resume_noirq flags: wake=1 armed=2 disabled=4 masked=8");
static int irq_types[2] = { -ENODATA, -ENODATA };
module_param_array(irq_types, int, NULL, 0444);
MODULE_PARM_DESC(irq_types, "IRQ trigger type at suspend_noirq,resume_noirq");
static unsigned int phase_counts[4];
module_param_array(phase_counts, uint, NULL, 0444);
MODULE_PARM_DESC(phase_counts, "Callback counts: suspend_late,suspend_noirq,resume_noirq,resume_early");

static void pcie_wake_sample_level(struct device *dev, unsigned int index)
{
	struct pcie_wake_context *ctx = dev_get_drvdata(dev);
	int level = -ENODEV;

	/* Never take the parent lock; cleanup waits here for in-flight readers. */
	mutex_lock(&ctx->gpio_lock);
	if (READ_ONCE(attached))
		level = gpiod_get_raw_value_cansleep(ctx->gpio);
	WRITE_ONCE(levels[index], level);
	mutex_unlock(&ctx->gpio_lock);
}

static void pcie_wake_sample_irq(struct device *dev, unsigned int index)
{
	struct pcie_wake_context *ctx = dev_get_drvdata(dev);
	struct irq_data *data;
	int state = -ENODEV, type = -ENODEV;

	/* Software only: no GPIO access or sleeping locks in noirq callbacks. */
	if (READ_ONCE(attached)) {
		data = irq_get_irq_data(ctx->irq);
		if (data) {
			state = (irqd_is_wakeup_set(data) ? 1 : 0) |
				(irqd_is_wakeup_armed(data) ? 2 : 0) |
				(irqd_irq_disabled(data) ? 4 : 0) |
				(irqd_irq_masked(data) ? 8 : 0);
			type = irqd_get_trigger_type(data);
		}
	}
	/* GPIO IRQ mapping stays valid across PCIe unbind while TLMM stays bound. */
	if (!READ_ONCE(attached))
		state = type = -ENODEV;
	WRITE_ONCE(irq_states[index], state);
	WRITE_ONCE(irq_types[index], type);
}

static int pcie_wake_observer_prepare(struct device *dev)
{
	/* A positive prepare result could bypass the phase callbacks. */
	(void)dev;
	return 0;
}

static int pcie_wake_observer_suspend_late(struct device *dev)
{
	pcie_wake_sample_level(dev, 0);
	WRITE_ONCE(phase_counts[0], READ_ONCE(phase_counts[0]) + 1);
	return 0;
}

static int pcie_wake_observer_suspend_noirq(struct device *dev)
{
	pcie_wake_sample_irq(dev, 0);
	WRITE_ONCE(phase_counts[1], READ_ONCE(phase_counts[1]) + 1);
	return 0;
}

static int pcie_wake_observer_resume_noirq(struct device *dev)
{
	pcie_wake_sample_irq(dev, 1);
	WRITE_ONCE(phase_counts[2], READ_ONCE(phase_counts[2]) + 1);
	return 0;
}

static int pcie_wake_observer_resume_early(struct device *dev)
{
	pcie_wake_sample_level(dev, 1);
	WRITE_ONCE(phase_counts[3], READ_ONCE(phase_counts[3]) + 1);
	return 0;
}

static const struct dev_pm_ops pcie_wake_observer_pm = {
	.prepare = pcie_wake_observer_prepare,
	.suspend_late = pcie_wake_observer_suspend_late,
	.suspend_noirq = pcie_wake_observer_suspend_noirq,
	.resume_noirq = pcie_wake_observer_resume_noirq,
	.resume_early = pcie_wake_observer_resume_early,
};

static const struct device_type pcie_wake_observer_type = {
	.name = "oneplus8-pcie-wake-observer",
	.pm = &pcie_wake_observer_pm,
};

static int pcie_wake_add_observer(struct pcie_wake_context *ctx)
{
	struct platform_device *observer;
	int ret;

	/* Platform core owns final release, even if references outlive unregister. */
	observer = platform_device_alloc("oneplus8-pcie-wake-observer", PLATFORM_DEVID_NONE);
	if (!observer)
		return -ENOMEM;
	observer->dev.parent = ctx->dev;
	observer->dev.type = &pcie_wake_observer_type;
	dev_set_drvdata(&observer->dev, ctx);
	/* Default runtime PM remains disabled; no hardware driver is registered. */
	ret = platform_device_add(observer);
	if (ret) {
		platform_device_put(observer);
		return ret;
	}
	ctx->observer = observer;
	return 0;
}

/* The sleep fence is held, and the PCIe device lock must not be held. */
static void pcie_wake_remove_observer(struct pcie_wake_context *ctx)
{
	if (ctx->observer) {
		platform_device_unregister(ctx->observer);
		ctx->observer = NULL;
	}
}

/* Called under device_lock, including by controller unbind. No sleep lock here. */
static void pcie_wake_cleanup(void *data)
{
	struct pcie_wake_context *ctx = data;

	mutex_lock(&ctx->gpio_lock);
	/* Later callbacks remain inert until the observer is unregistered on exit. */
	WRITE_ONCE(attached, false);
	WRITE_ONCE(wake_irq, -1);
	ctx->action_registered = false;
	if (ctx->irq_owned) {
		dev_pm_clear_wake_irq(ctx->dev);
		ctx->irq_owned = false;
	}
	if (ctx->policy_owned) {
		/* Disable the allocated source before removing wake capability. */
		device_init_wakeup(ctx->dev, false);
		device_set_wakeup_capable(ctx->dev, ctx->original_capable);
		ctx->policy_owned = false;
	}
	if (ctx->type_changed) {
		ctx->restore_error = irq_set_irq_type(ctx->irq, ctx->original_type);
		if (ctx->restore_error)
			dev_warn(ctx->dev, "wake probe: IRQ type restore failed: %d\n",
				 ctx->restore_error);
		ctx->type_changed = false;
	}
	if (ctx->gpio) {
		gpiod_put(ctx->gpio);
		ctx->gpio = NULL;
	}
	mutex_unlock(&ctx->gpio_lock);
}

static int pcie_wake_attach(struct pcie_wake_context *ctx)
{
	struct device *dev = ctx->dev;
	int ret;

	if (!dev->driver || strcmp(dev->driver->name, "qcom-pcie"))
		return -ENODEV;
	if (dev->power.wakeirq)
		return -EBUSY;

	ctx->gpio = gpiod_get(dev, "wake", GPIOD_IN);
	if (IS_ERR(ctx->gpio)) {
		ret = PTR_ERR(ctx->gpio);
		ctx->gpio = NULL;
		return ret;
	}
	ret = gpiod_get_raw_value_cansleep(ctx->gpio);
	if (ret != 1) {
		ret = ret < 0 ? ret : -EBUSY;
		goto cleanup;
	}
	ctx->irq = gpiod_to_irq(ctx->gpio);
	if (ctx->irq < 0) {
		ret = ctx->irq;
		goto cleanup;
	}
	ctx->original_type = irq_get_trigger_type(ctx->irq);
	/* PCIe WAKE# is active-low, independent of this DT's descriptor polarity. */
	ret = irq_set_irq_type(ctx->irq, IRQ_TYPE_EDGE_FALLING);
	if (ret)
		goto cleanup;
	/* NONE means the fresh mapping had no prior trigger configuration to restore. */
	ctx->type_changed = ctx->original_type != IRQ_TYPE_NONE &&
		ctx->original_type != IRQ_TYPE_EDGE_FALLING;
	ctx->original_capable = device_can_wakeup(dev);
	if (!device_may_wakeup(dev)) {
		/* Even an allocation failure can have changed can_wakeup. */
		ctx->policy_owned = true;
		ret = device_init_wakeup(dev, true);
		if (ret)
			goto cleanup;
	}
	ret = dev_pm_set_dedicated_wake_irq(dev, ctx->irq);
	if (ret)
		goto cleanup;
	ctx->irq_owned = true;
	ret = devm_add_action_or_reset(dev, pcie_wake_cleanup, ctx);
	if (ret)
		return ret; /* The API already called cleanup exactly once. */
	ctx->action_registered = true;
	WRITE_ONCE(wake_irq, ctx->irq);
	WRITE_ONCE(attached, true);
	dev_info(dev, "wake probe: attached input-only WAKE# IRQ %d\n", ctx->irq);
	return 0;

cleanup:
	pcie_wake_cleanup(ctx);
	return ctx->restore_error ? ctx->restore_error : ret;
}

static int __init pcie_wake_init(void)
{
	struct device_node *node;
	struct platform_device *pdev;
	unsigned int flags;
	int ret;

	if (!of_machine_is_compatible("oneplus,instantnoodle"))
		return -ENODEV;
	node = of_find_node_by_path("/soc@0/pcie@1c10000");
	if (!node)
		return -ENODEV;
	if (!of_device_is_compatible(node, "qcom,pcie-sm8250")) {
		of_node_put(node);
		return -ENODEV;
	}
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -ENODEV;
	memset(&context, 0, sizeof(context));
	mutex_init(&context.gpio_lock);
	memset(phase_counts, 0, sizeof(phase_counts));
	levels[0] = levels[1] = -ENODATA;
	irq_states[0] = irq_states[1] = -ENODATA;
	irq_types[0] = irq_types[1] = -ENODATA;
	context.dev = &pdev->dev; /* Keep this reference even if unbind runs cleanup. */
	context.irq = -1;
	flags = lock_system_sleep();
	device_lock(context.dev);
	ret = pcie_wake_attach(&context);
	device_unlock(context.dev);
	if (!ret)
		ret = pcie_wake_add_observer(&context);
	device_lock(context.dev);
	if (!ret && !READ_ONCE(attached))
		ret = -ENODEV; /* Parent unbound while the observer was added. */
	if (ret && context.action_registered)
		devm_release_action(context.dev, pcie_wake_cleanup, &context);
	device_unlock(context.dev);
	if (ret)
		pcie_wake_remove_observer(&context);
	unlock_system_sleep(flags);
	if (ret) {
		put_device(context.dev);
		context.dev = NULL;
	}
	return ret;
}

static void __exit pcie_wake_exit(void)
{
	unsigned int flags = lock_system_sleep();

	pcie_wake_remove_observer(&context);
	device_lock(context.dev);
	if (context.action_registered)
		devm_release_action(context.dev, pcie_wake_cleanup, &context);
	/* If unbind already cleaned up, never touch the next driver's resources. */
	device_unlock(context.dev);
	unlock_system_sleep(flags);
	put_device(context.dev);
	context.dev = NULL;
}
module_init(pcie_wake_init);
module_exit(pcie_wake_exit);
MODULE_DESCRIPTION("Exact-kernel OnePlus 8 PCIe2 WAKE# diagnostic adapter");
MODULE_AUTHOR("Jean Lucas <jean@4ray.co>");
MODULE_LICENSE("GPL");

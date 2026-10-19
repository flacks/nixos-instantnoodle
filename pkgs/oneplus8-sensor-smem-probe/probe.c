// SPDX-License-Identifier: GPL-2.0-only
/* Reversible sensor configuration for the two-source IN2017 stock SLPI ABI. */
#include <linux/io.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/remoteproc.h>
#include <linux/soc/qcom/smem.h>
#include "stock-config.h"

#define SENSOR_ITEM 130
#include "firmware-path.h"

static_assert(sizeof(stock_sensor_table) == SENSOR_SIZE);
static void __iomem *sensor_memory;
static struct device *slpi_device;
static bool configured;

/* The initial item is entirely zero. Refuse unrelated or concurrent edits. */
static bool matches(bool selected)
{
	unsigned int i;

	for (i = 0; i < SENSOR_SIZE; i++) {
		u8 expected = 0;

		if (selected)
			expected = stock_sensor_table[i / 4] >> (8 * (i % 4));
		if (readb(sensor_memory + i) != expected)
			return false;
	}
	return true;
}

static int set_configured(const char *value, const struct kernel_param *kp)
{
	struct rproc *rproc;
	bool next;
	unsigned int i;
	int ret;

	ret = kstrtobool(value, &next);
	if (ret)
		return ret;
	/* Never apply through insmod parameters before the identity checks. */
	if (!sensor_memory || !slpi_device)
		return -EAGAIN;
	rproc = container_of(slpi_device, struct rproc, dev);
	ret = mutex_lock_interruptible(&rproc->lock);
	if (ret)
		return ret;
	if (rproc->state != RPROC_OFFLINE) {
		ret = -EBUSY;
		goto out;
	}
	if (next && strcmp(rproc->firmware, STOCK_FIRMWARE)) {
		ret = -EINVAL;
		goto out;
	}
	if (!matches(configured)) {
		ret = -EUCLEAN;
		goto out;
	}
	if (next == configured)
		goto out;
	/* A selected table pins this module until an explicit offline restore. */
	if (next && !try_module_get(THIS_MODULE)) {
		ret = -ENODEV;
		goto out;
	}
	/* Every other word remains zero; only modify the selected configuration. */
	for (i = 0; i < ARRAY_SIZE(stock_sensor_table); i++)
		if (stock_sensor_table[i])
			writel(next ? stock_sensor_table[i] : 0, sensor_memory + i * 4);
	wmb();
	configured = next;
	if (!next)
		module_put(THIS_MODULE);
	pr_info("oneplus8 sensors: motion/light/proximity configuration %s\n",
		next ? "applied" : "restored");
out:
	mutex_unlock(&rproc->lock);
	return ret;
}

static const struct kernel_param_ops configured_ops = {
	.set = set_configured,
	.get = param_get_bool,
};
module_param_cb(configured, &configured_ops, &configured, 0600);
MODULE_PARM_DESC(configured, "Apply or restore stock motion/light/proximity configuration while SLPI is offline");

static int match_slpi(struct device *dev, const void *unused)
{
	struct rproc *rproc;

	if (!dev->class || strcmp(dev->class->name, "remoteproc"))
		return 0;
	rproc = container_of(dev, struct rproc, dev);
	return !strcmp(rproc->name, "slpi");
}

static int __init sensor_probe_init(void)
{
	struct platform_device *pdev;
	struct device_node *node;
	size_t size;
	void *memory;

	if (!of_machine_is_compatible("oneplus,instantnoodle"))
		return -ENODEV;
	memory = qcom_smem_get(QCOM_SMEM_HOST_ANY, SENSOR_ITEM, &size);
	if (IS_ERR(memory))
		return PTR_ERR(memory);
	if (size != SENSOR_SIZE)
		return -EINVAL;
	sensor_memory = (void __iomem *)memory;
	if (!matches(false))
		return -EUCLEAN;
	node = of_find_compatible_node(NULL, NULL, "qcom,sm8250-slpi-pas");
	if (!node)
		return -ENODEV;
	pdev = of_find_device_by_node(node);
	of_node_put(node);
	if (!pdev)
		return -ENODEV;
	slpi_device = device_find_child(&pdev->dev, NULL, match_slpi);
	put_device(&pdev->dev);
	if (!slpi_device)
		return -ENODEV;
	pr_info("oneplus8 sensors: validated zeroed %zu-byte item; no changes applied\n", size);
	return 0;
}

static void __exit sensor_probe_exit(void)
{
	/* The self-reference prevents removal while configured. */
	put_device(slpi_device);
}

module_init(sensor_probe_init);
module_exit(sensor_probe_exit);
MODULE_DESCRIPTION("Reversible OnePlus 8 stock sensor SMEM configuration");
MODULE_LICENSE("GPL");

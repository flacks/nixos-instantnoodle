/* SPDX-License-Identifier: GPL-2.0 */
#ifndef PCIE_WAKE_KERNEL_SHIM_H
#define PCIE_WAKE_KERNEL_SHIM_H
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define __init
#define __exit
#define module_param(name, type, mode)
#define module_param_array(name, type, count, mode)
#define MODULE_PARM_DESC(name, text)
#define MODULE_DESCRIPTION(text)
#define MODULE_AUTHOR(text)
#define MODULE_LICENSE(text)
#define module_init(fn) static int probe_load(void) { return fn(); }
#define module_exit(fn) static void probe_unload(void) { fn(); }
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, v) ((x) = (v))
#define ERR_PTR(error) ((void *)(intptr_t)(error))
#define PTR_ERR(pointer) ((int)(intptr_t)(pointer))
#define IS_ERR(pointer) ((uintptr_t)(pointer) >= (uintptr_t)-4095)
#define GPIOD_IN 1
#define IRQ_TYPE_NONE 0
#define IRQ_TYPE_EDGE_RISING 1
#define IRQ_TYPE_EDGE_FALLING 2
#define PLATFORM_DEVID_NONE -1
#define dev_info(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) ((void)(dev))

struct device_node { int unused; };
struct wakeup_source { int unused; };
struct wake_irq { int unused; };
struct gpio_desc { int unused; };
struct device_driver { const char *name; };
struct mutex { bool locked; };
struct device;
struct dev_pm_ops {
	int (*prepare)(struct device *dev);
	int (*suspend_late)(struct device *dev);
	int (*suspend_noirq)(struct device *dev);
	int (*resume_noirq)(struct device *dev);
	int (*resume_early)(struct device *dev);
};
struct device_type { const char *name; const struct dev_pm_ops *pm; };
struct irq_data { unsigned int flags; };
struct device {
	struct device_driver *driver;
	struct device_node *of_node;
	struct device *parent;
	const struct device_type *type;
	void *driver_data;
	struct {
		bool can_wakeup;
		struct wakeup_source *wakeup;
		struct wake_irq *wakeirq;
	} power;
};
struct platform_device { struct device dev; };

static unsigned int lock_system_sleep(void);
static void unlock_system_sleep(unsigned int flags);
static void device_lock(struct device *dev);
static void device_unlock(struct device *dev);
static bool of_machine_is_compatible(const char *name);
static struct device_node *of_find_node_by_path(const char *path);
static bool of_device_is_compatible(const struct device_node *node, const char *name);
static struct platform_device *of_find_device_by_node(struct device_node *node);
static void of_node_put(struct device_node *node);
static void put_device(struct device *dev);
static struct gpio_desc *gpiod_get(struct device *dev, const char *name, int flags);
static void gpiod_put(struct gpio_desc *gpio);
static int gpiod_get_raw_value_cansleep(const struct gpio_desc *gpio);
static int gpiod_to_irq(const struct gpio_desc *gpio);
static unsigned int irq_get_trigger_type(unsigned int irq);
static int irq_set_irq_type(unsigned int irq, unsigned int type);
static bool device_can_wakeup(struct device *dev);
static bool device_may_wakeup(struct device *dev);
static void device_set_wakeup_capable(struct device *dev, bool enabled);
static int device_init_wakeup(struct device *dev, bool enabled);
static int dev_pm_set_dedicated_wake_irq(struct device *dev, int irq);
static void dev_pm_clear_wake_irq(struct device *dev);
static int devm_add_action_or_reset(struct device *dev, void (*action)(void *), void *data);
static void devm_release_action(struct device *dev, void (*action)(void *), void *data);
static void mutex_init(struct mutex *lock);
static void mutex_lock(struct mutex *lock);
static void mutex_unlock(struct mutex *lock);
static struct platform_device *platform_device_alloc(const char *name, int id);
static int platform_device_add(struct platform_device *dev);
static void platform_device_put(struct platform_device *dev);
static void platform_device_unregister(struct platform_device *dev);
static inline void *dev_get_drvdata(struct device *dev) { return dev->driver_data; }
static inline void dev_set_drvdata(struct device *dev, void *data) { dev->driver_data = data; }
static struct irq_data *irq_get_irq_data(unsigned int irq);
static inline bool irqd_is_wakeup_set(struct irq_data *data) { return data->flags & 1; }
static inline bool irqd_is_wakeup_armed(struct irq_data *data) { return data->flags & 2; }
static inline bool irqd_irq_disabled(struct irq_data *data) { return data->flags & 4; }
static inline bool irqd_irq_masked(struct irq_data *data) { return data->flags & 8; }
static unsigned int irqd_get_trigger_type(struct irq_data *data);
#endif

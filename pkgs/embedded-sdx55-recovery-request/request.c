// SPDX-License-Identifier: GPL-2.0-only
// Copyright (c) 2026 Jean Lucas <jean@4ray.co>
#include <linux/device.h>
#include <linux/device/driver.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/mhi.h>
#include <linux/mhi-recovery-client.h>
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/string.h>
#include "internal.h"

static bool armed;
static unsigned long long expected_generation;
static char *expected_controller;
static int result;
static bool applied;

module_param_named(armed, armed, bool, 0400);
module_param_named(expected_generation, expected_generation, ullong, 0400);
module_param_named(controller, expected_controller, charp, 0400);
module_param_named(result, result, int, 0400);
module_param_named(applied, applied, bool, 0400);
MODULE_PARM_DESC(armed, "Submit one approved recovery test request during load");
MODULE_PARM_DESC(expected_generation, "Exact current modem context generation");
MODULE_PARM_DESC(controller, "Exact original MHI controller device name");

struct controller_search {
	const char *name;
	struct mhi_device *found;
};

static int find_controller(struct device *dev, void *data)
{
	struct controller_search *search = data;
	struct mhi_device *mhi_dev;

	if (!dev->bus || !dev->bus->name || strcmp(dev->bus->name, "mhi") ||
	    !dev_name(dev) || strcmp(dev_name(dev), search->name))
		return 0;
	mhi_dev = to_mhi_device(dev);
	if (mhi_dev->dev_type != MHI_DEVICE_CONTROLLER)
		return 0;
	if (search->found)
		return -EEXIST;
	get_device(dev);
	search->found = mhi_dev;
	return 0;
}

static int __init oneplus8_recovery_request_init(void)
{
	struct controller_search search = { .name = expected_controller };
	struct mhi_controller *controller;
	struct pci_dev *pci;
	int token;

	result = 0;
	applied = false;
	if (!armed)
		return 0;
	if (!expected_generation || !expected_controller || !expected_controller[0]) {
		result = -EINVAL;
		return result;
	}
	pci = pci_get_domain_bus_and_slot(2, 1, PCI_DEVFN(0, 0));
	if (!pci) {
		result = -ENODEV;
		return result;
	}
	/* Serialize initial controller acquisition against PCI driver removal.
	 * The subsequent short MHI lease joins operational recovery teardown.
	 */
	if (!device_trylock(&pci->dev)) {
		result = -EBUSY;
		goto put_pci;
	}
	if (pci->vendor != 0x17cb || pci->device != 0x0306 ||
	    !pci->dev.driver || strcmp(pci->dev.driver->name, "mhi-pci-generic")) {
		result = -ENODEV;
		goto unlock_pci;
	}
	result = device_for_each_child(&pci->dev, &search, find_controller);
	if (result)
		goto put_child;
	if (!search.found) {
		result = -ENODEV;
		goto unlock_pci;
	}
	controller = search.found->mhi_cntrl;
	if (!controller || controller->cntrl_dev != &pci->dev) {
		result = -ENODEV;
		goto put_child;
	}
	token = mhi_recovery_operation_get(controller);
	if (token <= 0) {
		result = token ? token : -EOPNOTSUPP;
		goto put_child;
	}
	if (mhi_recovery_blocked(controller))
		result = -EBUSY;
	else if (mhi_recovery_context_generation(controller) != expected_generation)
		result = -ESTALE;
	else {
		/* Existing core rechecks this generation under its own short lease
		 * and lock, blocks new transport and queues the normal owner. It
		 * never stores a callback or pointer into this test module.
		 */
		result = mhi_recovery_request_generation(controller, expected_generation);
		applied = !result;
	}
	mhi_recovery_operation_put(controller, token);
put_child:
	if (search.found)
		put_device(&search.found->dev);
unlock_pci:
	device_unlock(&pci->dev);
put_pci:
	pci_dev_put(pci);
	return result;
}

static void __exit oneplus8_recovery_request_exit(void)
{
	/* No async work, hardware lifetime or recovery callback is owned here. */
}

module_init(oneplus8_recovery_request_init);
module_exit(oneplus8_recovery_request_exit);
MODULE_LICENSE("GPL");
MODULE_AUTHOR("Jean Lucas <jean@4ray.co>");
MODULE_DESCRIPTION("One-shot expected-generation request for modem recovery tests");

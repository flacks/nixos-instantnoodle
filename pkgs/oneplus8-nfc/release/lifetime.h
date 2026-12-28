// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_RELEASE_LIFETIME_H
#define OP8_NFC_RELEASE_LIFETIME_H

#ifdef __KERNEL__
#include <linux/pm_runtime.h>
#include <linux/suspend.h>
#include "board.h"
#endif

/*
 * One transaction, one boot. Only a successful, known release allows
 * cleanup of the power references. A late interrupt completes static
 * storage in owner.h and never gets a pointer to this structure.
 */
struct op8_lifetime {
	struct device *dev[OP8_PHY + 1];
	struct module *phy_owner;
	struct device *consumer;
	struct regulator *supply;
	struct clk *active;
	struct clk *xo;
	bool usb_active;
	bool rsc_active;
	bool retained;
};

static struct op8_lifetime op8_hold;
static DEFINE_MUTEX(op8_run_lock);
static bool op8_attempted;

/* Registered and removed under system_transition_mutex. No device access. */
static int op8_suspend(struct notifier_block *nb, unsigned long action, void *data)
{
	switch (action) {
	case PM_SUSPEND_PREPARE:
	case PM_HIBERNATION_PREPARE:
	case PM_RESTORE_PREPARE:
		if (READ_ONCE(op8_hold.retained))
			return notifier_from_errno(-EBUSY);
	}
	return NOTIFY_DONE;
}

static struct notifier_block op8_sleep_guard = {
	.notifier_call = op8_suspend,
};

static int op8_claim(struct op8_lifetime *s, struct op8_board *b, enum op8_index i)
{
	static const char *const names[] = {
		[OP8_RSC] = "rpmh",
		[OP8_CLK] = "clk-rpmh",
		[OP8_BANK] = "qcom-rpmh-regulator",
		[OP8_USB] = "dwc3-qcom",
		[OP8_PHY] = "qcom-snps-hs-femto-v2-phy",
	};
	struct platform_device *pdev = of_find_device_by_node(b->node[i]);
	struct device *dev;

	if (!pdev)
		return -ENODEV;
	dev = &pdev->dev;
	if (!device_trylock(dev)) {
		put_device(dev);
		return -EBUSY;
	}
	s->dev[i] = dev;
	/* Driver core can temporarily drop the device lock while unbinding. */
	if (!device_is_registered(dev) || dev->of_node != b->node[i] ||
	    !device_is_bound(dev) || dev->links.status != DL_DEV_DRIVER_BOUND ||
	    !dev->driver || strcmp(dev->driver->name, names[i]) ||
	    (i == OP8_RSC && !dev_get_drvdata(dev)))
		return -ENODEV;
	if ((i == OP8_CLK || i == OP8_BANK) && dev->parent != s->dev[OP8_RSC])
		return -ENODEV;
	if (i == OP8_PHY) {
		if (!dev->driver->owner || !try_module_get(dev->driver->owner))
			return -ENODEV;
		s->phy_owner = dev->driver->owner;
	} else if (dev->driver->owner) {
		/* All other suppliers in this diagnostic must be built in. */
		return -ENODEV;
	}
	return 0;
}

static int op8_acquire(struct op8_lifetime *s, struct op8_board *b)
{
	struct of_phandle_args spec = {
		.np = b->node[OP8_CLK], .args_count = 1,
		.args = { RPMH_LN_BB_CLK3_A },
	};
	struct of_phandle_args xo = { .np = b->node[OP8_XO] };
	struct platform_device *fallback;
	bool bound;
	int i, ret;

	/* Accept only the early fixed XO, never a removable fallback driver. */
	fallback = of_find_device_by_node(b->node[OP8_XO]);
	if (fallback) {
		put_device(&fallback->dev);
		return -ENODEV;
	}
	for (i = OP8_RSC; i <= OP8_PHY; i++) {
		ret = op8_claim(s, b, i);
		if (ret)
			return ret;
	}
	if (pm_runtime_get_if_active(s->dev[OP8_USB]) != 1)
		return -EAGAIN;
	s->usb_active = true;

	/* The RSC can let the CPU cluster idle between completed requests. */
	if (!s->dev[OP8_RSC]->pm_domain || !pm_runtime_enabled(s->dev[OP8_RSC]))
		return -EOPNOTSUPP;
	ret = pm_runtime_resume_and_get(s->dev[OP8_RSC]);
	if (ret)
		return ret;
	s->rsc_active = true;

	mutex_lock(&rpmh_clk_lock);
	bound = op8_pair() && op8_ao->dev == s->dev[OP8_CLK];
	mutex_unlock(&rpmh_clk_lock);
	if (!bound)
		return -ENODEV;
	s->active = of_clk_get_from_provider(&spec);
	if (IS_ERR_OR_NULL(s->active))
		return s->active ? PTR_ERR(s->active) : -ENODEV;
	s->xo = of_clk_get_from_provider(&xo);
	if (IS_ERR_OR_NULL(s->xo))
		return s->xo ? PTR_ERR(s->xo) : -ENODEV;
	if (!clk_is_match(s->xo, clk_get_parent(s->active)))
		return -ENODEV;

	s->consumer = root_device_register("op8-nfc-release");
	if (IS_ERR_OR_NULL(s->consumer))
		return s->consumer ? PTR_ERR(s->consumer) : -ENODEV;
	s->supply = of_regulator_get_optional(s->consumer, b->node[OP8_PHY], "vdda18");
	if (IS_ERR_OR_NULL(s->supply))
		return s->supply ? PTR_ERR(s->supply) : -ENODEV;

	ret = op8_bb3_check(s->active, s->supply, &s->retained);
	if (!ret && (regulator_is_enabled(s->supply) != 1 ||
		     regulator_get_voltage(s->supply) != 1800000)) {
		/* USB should still own the rail. Do not attempt a second drop. */
		s->retained = true;
		return -EIO;
	}
	return ret;
}

static void op8_finish(struct op8_lifetime *s)
{
	int i;

	if (!s->retained) {
		if (!IS_ERR_OR_NULL(s->supply))
			regulator_put(s->supply);
		if (!IS_ERR_OR_NULL(s->consumer))
			root_device_unregister(s->consumer);
		if (!IS_ERR_OR_NULL(s->xo))
			clk_put(s->xo);
		if (!IS_ERR_OR_NULL(s->active))
			clk_put(s->active);
		if (s->rsc_active)
			pm_runtime_put(s->dev[OP8_RSC]);
		if (s->usb_active)
			pm_runtime_put(s->dev[OP8_USB]);
		if (s->phy_owner)
			module_put(s->phy_owner);
	}
	/* Never carry a task-owned mutex across return, even on quarantine. */
	for (i = OP8_PHY; i >= OP8_RSC; i--) {
		if (!s->dev[i])
			continue;
		device_unlock(s->dev[i]);
		if (!s->retained)
			put_device(s->dev[i]);
	}
	if (!s->retained)
		*s = (struct op8_lifetime){};
}

/*
 * Only the manual diagnostic worker may enter. A retained session
 * is terminal. Stop the experiment and reboot normally. Do not unbind,
 * remove devices or overlay this static tree. References alone cannot
 * prevent a driver from being forcibly detached after unlocking.
 */
static int __used op8_run_once(void)
{
	struct op8_board board = {};
	int ret = -EBUSY;

	if (!mutex_trylock(&op8_run_lock))
		return -EBUSY;
	if (op8_attempted)
		goto out;
	op8_attempted = true;
	/* Run only on a nonfreezable worker. Never wait out a suspend/reboot. */
	if (!(current->flags & PF_NOFREEZE) || !mutex_trylock(&system_transition_mutex))
		goto out;
	if (system_state != SYSTEM_RUNNING)
		goto unlock;
	if (op8_expired()) {
		ret = -ETIMEDOUT;
		goto unlock;
	}
	ret = op8_board_get(&board);
	if (ret)
		goto put;
	ret = register_pm_notifier(&op8_sleep_guard);
	if (ret)
		goto put;
	ret = op8_acquire(&op8_hold, &board);
	op8_finish(&op8_hold);
	if (!op8_hold.retained && unregister_pm_notifier(&op8_sleep_guard) && !ret)
		ret = -EIO;
put:
	op8_board_put(&board);
unlock:
	mutex_unlock(&system_transition_mutex);
out:
	mutex_unlock(&op8_run_lock);
	return ret;
}
#endif

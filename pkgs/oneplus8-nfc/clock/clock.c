// SPDX-License-Identifier: GPL-2.0
/* One bounded reference clock vote. No pin, bus or controller access. */
#include <linux/clk.h>
#include <linux/clk-provider.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/err.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/string.h>
#include <linux/suspend.h>
#include <dt-bindings/clock/qcom,rpmh.h>
#include <soc/qcom/cmd-db.h>

#define CLOCK_PATH "/soc@0/rsc@18200000/clock-controller"

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Allow one active-only BB3 request for approximately 100 ms");

/* Output only. Unlike module parameters, users cannot set this on insertion. */
static bool completed;

static int reject_result(const char *value, const struct kernel_param *kp)
{
	return -EPERM;
}

static const struct kernel_param_ops result_ops = {
	.set = reject_result,
	.get = param_get_bool,
};
module_param_cb(completed, &result_ops, &completed, 0400);
MODULE_PARM_DESC(completed, "Software clock vote observed and released");

static bool matches(struct clk *clk, const char *name)
{
	struct clk *parent = clk_get_parent(clk);

	return parent && !IS_ERR(parent) &&
	       !strcmp(__clk_get_name(parent), "xo_board") &&
	       clk_get_rate(parent) == 38400000 &&
	       !strcmp(__clk_get_name(clk), name) &&
	       clk_get_rate(clk) == 19200000;
}

static int vote_once(struct clk *regular, struct clk *active)
{
	struct clk_hw *peer = __clk_get_hw(regular);
	struct clk_hw *hw = __clk_get_hw(active);
	int ret;

	if (!peer || !hw || peer == hw ||
	    !matches(regular, "ln_bb_clk3") || !matches(active, "ln_bb_clk3_ao"))
		return -ENODEV;
	/* This provider exposes CCF preparation counts, not pad feedback. */
	if (clk_hw_is_prepared(peer) || clk_hw_is_prepared(hw))
		return -EBUSY;
	ret = clk_prepare_enable(active);
	if (ret)
		return ret;
	if (!clk_hw_is_prepared(hw) || clk_hw_is_prepared(peer))
		ret = -EIO;
	else
		msleep(100);
	clk_disable_unprepare(active);
	if (clk_hw_is_prepared(hw) || clk_hw_is_prepared(peer))
		return -EBUSY;
	return ret;
}

static int check_provider(struct device_node *node)
{
	struct of_phandle_args spec = {
		.np = node,
		.args_count = 1,
		.args = { RPMH_LN_BB_CLK3 },
	};
	struct clk *regular, *active;
	int ret;

	regular = of_clk_get_from_provider(&spec);
	if (IS_ERR(regular))
		return PTR_ERR(regular);
	if (!regular)
		return -ENODEV;
	spec.args[0] = RPMH_LN_BB_CLK3_A;
	active = of_clk_get_from_provider(&spec);
	if (IS_ERR(active))
		ret = PTR_ERR(active);
	else if (!active)
		ret = -ENODEV;
	else {
		ret = vote_once(regular, active);
		clk_put(active);
	}
	clk_put(regular);
	return ret;
}

static int __init clock_init(void)
{
	struct device_node *node;
	struct platform_device *controller;
	struct device *dev;
	unsigned int flags;
	u32 cells;
	int ret = -ENODEV;

	if (!arm)
		return -EPERM;
	if (!of_machine_is_compatible("oneplus,instantnoodle") ||
	    cmd_db_read_addr("lnbclka3") != 0x42900 ||
	    cmd_db_read_slave_id("lnbclka3") != CMD_DB_HW_VRM)
		return -ENODEV;

	node = of_find_node_by_path(CLOCK_PATH);
	if (!node)
		return -ENODEV;
	if (!of_device_is_available(node) ||
	    !of_device_is_compatible(node, "qcom,sm8250-rpmh-clk") ||
	    of_property_read_u32(node, "#clock-cells", &cells) || cells != 1)
		goto put_node;
	controller = of_find_device_by_node(node);
	if (!controller)
		goto put_node;
	dev = &controller->dev;
	flags = lock_system_sleep();
	if (!device_trylock(dev)) {
		ret = -EBUSY;
		goto unlock_sleep;
	}
	if (device_is_bound(dev) && dev->driver &&
	    !strcmp(dev->driver->name, "clk-rpmh"))
		ret = check_provider(node);
	device_unlock(dev);
unlock_sleep:
	unlock_system_sleep(flags);
	put_device(dev);
put_node:
	of_node_put(node);
	completed = !ret;
	return ret;
}

static void __exit clock_exit(void)
{
	/* No votes or references are held across module_init. */
}

module_init(clock_init);
module_exit(clock_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 candidate NFC reference clock vote diagnostic");

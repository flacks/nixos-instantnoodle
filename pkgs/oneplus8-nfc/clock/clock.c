// SPDX-License-Identifier: GPL-2.0
/* One bounded reference clock vote. No pin, bus or controller access. */
#include "bb3.h"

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

static int __init clock_init(void)
{
	unsigned int flags;
	int ret;

	if (!arm)
		return -EPERM;
	flags = lock_system_sleep();
	ret = check_bb3(100);
	unlock_system_sleep(flags);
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

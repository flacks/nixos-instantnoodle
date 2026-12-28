// SPDX-License-Identifier: GPL-2.0
/* Rehearse address and clock acquisition together, with no NFC transfers. */
#include "reservation.h"
#include "../clock/bb3.h"

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Reserve 0x28 and request active-only BB3 for 500 ms once");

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
MODULE_PARM_DESC(completed, "Reservation released and slider clients rechecked");

static int clock_window(void)
{
	/* Cover two nominal 200 ms slider polling intervals. */
	return check_bb3(500);
}

static int __init combined_init(void)
{
	int ret;

	if (!arm)
		return -EPERM;
	ret = check_reservation(clock_window);
	completed = !ret;
	return ret;
}

static void __exit combined_exit(void)
{
	/* Nothing is retained after insertion. */
}

module_init(combined_init);
module_exit(combined_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 NFC address and clock check without controller I/O");

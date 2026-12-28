// SPDX-License-Identifier: GPL-2.0
/* A one-shot address reservation. No transfer ops, GPIO requests or IRQs. */
#include "reservation.h"

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Allow a single address reservation on the checked bus");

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

static int __init observe_init(void)
{
	int ret;

	if (!arm)
		return -EPERM;
	ret = check_reservation(NULL);
	completed = !ret;
	return ret;
}

static void __exit observe_exit(void)
{
	/* Every resource was released before module_init returned. */
}

module_init(observe_init);
module_exit(observe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 NFC address reservation without controller I/O");

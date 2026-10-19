// SPDX-License-Identifier: GPL-2.0-only
/* Bounded diagnostic: no secure calls, capture or template access. */
#define NAME "oneplus8-fingerprint-lifecycle"
#include "board.h"

static bool exercise_power;
module_param(exercise_power, bool, 0400);
MODULE_PARM_DESC(exercise_power, "Opt in to one bounded power/reset/IRQ cycle after strap identification");
static int result = -EINPROGRESS;
module_param(result, int, 0444);
module_param(sensor_id, int, 0444);

static int __init lifecycle_init(void)
{
	int ret, cleanup;

	ret = board_acquire();
	if (!ret)
		ret = identify(!exercise_power);
	if (!ret && exercise_power)
		ret = power_on();
	cleanup = board_release();
	result = ret ? ret : cleanup;
	if (cleanup) {
		__module_get(THIS_MODULE);
		pr_err(NAME ": restoration failed=%d; retained pins; reboot required\n", cleanup);
		return 0;
	}
	pr_info(NAME ": result=%d power_test=%d; baseline pin settings requested and released; verify hardware readback\n",
		ret, exercise_power);
	return ret;
}

static void __exit lifecycle_exit(void)
{
	pr_info(NAME ": unloaded\n");
}

module_init(lifecycle_init);
module_exit(lifecycle_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Bounded OnePlus 8 Goodix strap and power/reset lifecycle diagnostic");

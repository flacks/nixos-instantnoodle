// SPDX-License-Identifier: GPL-2.0-only
/* Development power owner for the standard TEE userspace G5 client. */
#define NAME "oneplus8-fingerprint-power"
#include "board.h"
#include "control.h"
#include <linux/capability.h>
#include <linux/fs.h>
#include <linux/miscdevice.h>
#include <linux/mutex.h>
#include <linux/firmware/qcom/qcom_scm.h>

static DEFINE_MUTEX(control_lock);
static bool opened, attempted, owned, powered;
module_param(powered, bool, 0444);
module_param(owned, bool, 0444);

static int app_absent(void)
{
	u32 id;
	int ret = qcom_scm_qseecom_app_get_id("gfp9608", &id);

	return ret == -ENOENT ? 0 : ret ? ret : -EBUSY;
}

static int stop_power(void)
{
	int ret;

	if (!owned)
		return 0;
	/* The caller closes all app sessions first, while holding this device
	 * exclusively. A failed lookup or still-loaded app keeps board power.
	 */
	ret = app_absent();
	if (!ret)
		ret = board_release();
	if (ret)
		return ret;
	/* A fully powered session can be reused after verified app and board
	 * release. Failed initialization still requires an explicit module reload.
	 */
	if (powered)
		attempted = false;
	powered = false;
	owned = false;
	/* This ioctl's file reference still pins the module. */
	module_put(THIS_MODULE);
	return 0;
}

static int start_power(void)
{
	int ret, cleanup;

	if (attempted)
		return -EALREADY;
	ret = app_absent();
	if (ret)
		return ret;
	attempted = true;
	/* Closing the client must not remove power from an owned secure app.
	 * A new privileged owner may reopen this device and request cleanup.
	 */
	__module_get(THIS_MODULE);
	owned = true;
	ret = board_acquire();
	if (!ret)
		ret = identify(false);
	if (!ret && sensor_id != 1)
		ret = -ENODEV;
	if (!ret)
		ret = power_on();
	if (!ret) {
		powered = true;
		return 0;
	}
	cleanup = stop_power();
	if (cleanup)
		pr_err(NAME ": board retained after error %d; cleanup %d\n",
		       ret, cleanup);
	return ret;
}

static int control_open(struct inode *inode, struct file *file)
{
	int ret = 0;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	mutex_lock(&control_lock);
	if (opened)
		ret = -EBUSY;
	else
		opened = true;
	mutex_unlock(&control_lock);
	return ret;
}

static int control_release(struct inode *inode, struct file *file)
{
	mutex_lock(&control_lock);
	opened = false;
	mutex_unlock(&control_lock);
	return 0;
}

static long control_ioctl(struct file *file, unsigned int cmd,
			  unsigned long arg)
{
	int ret;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (arg)
		return -EINVAL;
	mutex_lock(&control_lock);
	switch (cmd) {
	case ONEPLUS8_FP_POWER_ON:
		ret = start_power();
		break;
	case ONEPLUS8_FP_POWER_OFF:
		ret = stop_power();
		break;
	default:
		ret = -ENOTTY;
	}
	mutex_unlock(&control_lock);
	return ret;
}

static const struct file_operations control_ops = {
	.owner = THIS_MODULE,
	.open = control_open,
	.release = control_release,
	.unlocked_ioctl = control_ioctl,
	.compat_ioctl = control_ioctl,
};

static struct miscdevice control_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = NAME,
	.fops = &control_ops,
	.mode = 0600,
};

static int __init control_init(void)
{
	return misc_register(&control_device);
}

static void __exit control_exit(void)
{
	misc_deregister(&control_device);
}
module_init(control_init);
module_exit(control_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Explicit OnePlus 8 G5 sensor power control");

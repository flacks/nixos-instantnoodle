// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_RELEASE_TRIGGER_H
#define OP8_NFC_RELEASE_TRIGGER_H

#ifdef __KERNEL__
#include <linux/capability.h>
#include <linux/debugfs.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/workqueue.h>
#endif

/* Temporary built-in diagnostic only. No write handler or variable payload. */
#define OP8_PULSE _IO('N', 0xe3)

enum op8_phase { OP8_IDLE, OP8_RUNNING, OP8_SUCCESS, OP8_FAILED, OP8_RETAINED };
static DEFINE_MUTEX(op8_control);
static enum op8_phase op8_phase;
static int op8_result;

/* Accept the simple unquoted arguments of this RAM image only. */
static bool op8_trial_boot(const char *line)
{
	bool marker = false, slot = false;
	size_t n;

	if (!line || strpbrk(line, "\"\n\r\v\f\240"))
		return false;
	for (line += strspn(line, " \t"); *line; line += strspn(line, " \t")) {
		n = strcspn(line, " \t");
		if ((n == 2 && !memcmp(line, "--", 2)) ||
		    !strncmp(line, "mobile-nixos.generation=", sizeof("mobile-nixos.generation=") - 1))
			return false;
		if (!strncmp(line, "op8.bb3", sizeof("op8.bb3") - 1)) {
			if (marker || n != sizeof("op8.bb3=1") - 1 || memcmp(line, "op8.bb3=1", n))
				return false;
			marker = true;
		}
		if (!strncmp(line, "androidboot.slot_suffix", sizeof("androidboot.slot_suffix") - 1)) {
			if (slot || n != sizeof("androidboot.slot_suffix=_a") - 1 ||
			    memcmp(line, "androidboot.slot_suffix=_a", n))
				return false;
			slot = true;
		}
		line += n;
	}
	return marker && slot;
}

static void op8_pulse_worker(struct work_struct *work)
{
	int ret = op8_run_once();

	mutex_lock(&op8_control);
	op8_result = ret;
	if (op8_hold.retained)
		op8_phase = OP8_RETAINED;
	else
		op8_phase = ret ? OP8_FAILED : OP8_SUCCESS;
	mutex_unlock(&op8_control);
}

static DECLARE_WORK(op8_work, op8_pulse_worker);

static long op8_submit(struct file *file, unsigned int cmd, unsigned long arg)
{
	int ret = 0;

	if (cmd != OP8_PULSE)
		return -ENOTTY;
	if (arg)
		return -EINVAL;
	if (!(file->f_mode & FMODE_WRITE) || !capable(CAP_SYS_ADMIN))
		return -EPERM;
	if (system_state != SYSTEM_RUNNING || !op8_trial_boot(saved_command_line))
		return -ENODEV;
	mutex_lock(&op8_control);
	if (op8_phase != OP8_IDLE) {
		ret = -EBUSY;
	} else {
		op8_phase = OP8_RUNNING;
		op8_start_deadline = ktime_add_ms(ktime_get_boottime(), 250);
		if (!queue_work(system_dfl_long_wq, &op8_work)) {
			op8_phase = OP8_FAILED;
			op8_result = ret = -EIO;
		}
	}
	mutex_unlock(&op8_control);
	return ret;
}

static ssize_t op8_status(struct file *file, char __user *buf, size_t count, loff_t *pos)
{
	static const char *const states[] = {
		[OP8_IDLE] = "idle", [OP8_RUNNING] = "running", [OP8_SUCCESS] = "success",
		[OP8_FAILED] = "failed", [OP8_RETAINED] = "retained",
	};
	char text[64];
	int n;

	mutex_lock(&op8_control);
	n = scnprintf(text, sizeof(text), "op8-bb3-v1 %s %d %u\n",
		      states[op8_phase], op8_result, (unsigned int)(op8_phase == OP8_RETAINED));
	mutex_unlock(&op8_control);
	return simple_read_from_buffer(buf, count, pos, text, n);
}

#ifdef __KERNEL__
static const struct file_operations op8_fops = {
	.open = nonseekable_open,
	.read = op8_status,
	.unlocked_ioctl = op8_submit,
};

/* Permanent file in this kernel only. Boot never queues a transaction. */
static int __init op8_control_init(void)
{
	struct dentry *file;

	if (!op8_trial_boot(saved_command_line) ||
	    !of_machine_is_compatible("oneplus,instantnoodle"))
		return 0;
	file = debugfs_create_file("op8-bb3-v1", 0600, NULL, NULL, &op8_fops);
	return PTR_ERR_OR_ZERO(file);
}
late_initcall(op8_control_init);
#endif
#endif

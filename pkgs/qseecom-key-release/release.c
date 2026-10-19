// SPDX-License-Identifier: GPL-2.0-only
/* Explicitly opted-in OnePlus 8 development key release. Firmware identity
 * must be checked by the caller before using this exact legacy protocol.
 */
#include <linux/capability.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/fs.h>
#include <linux/init.h>
#include <linux/miscdevice.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_tzmem.h>
#include <crypto/sha2.h>
#include "protocol.h"

static bool development_only;
module_param(development_only, bool, 0400);
MODULE_PARM_DESC(development_only, "Required explicit opt-in; not a verified-boot policy or TPM");

static DEFINE_MUTEX(provider_lock);
static struct qcom_tzmem_pool *pool;
static struct qkm_request request;
static bool pinned;
static u32 app_id;

struct key_file {
	struct mutex lock;
	u8 key[32];
	bool attempted, ready;
};

static int provider_send(struct qkm_request *p, u32 size)
{
	int ret;

	dma_wmb();
	ret = qcom_scm_qseecom_app_send(app_id, p->buffer, size,
				      p->buffer + size, QKM_BUFFER_SIZE - size);
	dma_rmb();
	return ret;
}

static int key_open(struct inode *inode, struct file *file)
{
	struct key_file *state;

	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	state = kzalloc(sizeof(*state), GFP_KERNEL);
	if (!state)
		return -ENOMEM;
	mutex_init(&state->lock);
	file->private_data = state;
	return nonseekable_open(inode, file);
}

static ssize_t key_write(struct file *file, const char __user *buffer,
			 size_t size, loff_t *offset)
{
	struct key_file *state = file->private_data;
	u8 *envelope;
	int ret;

	if (size < QKM_HEADER_SIZE || size > QKM_MAX_ENVELOPE)
		return -EINVAL;
	envelope = memdup_user(buffer, size);
	if (IS_ERR(envelope))
		return PTR_ERR(envelope);
	mutex_lock(&state->lock);
	if (state->attempted) {
		ret = -EBUSY;
		goto out;
	}
	state->attempted = true;
	if (!qkm_envelope_valid(envelope, size)) {
		ret = -EINVAL;
		goto out;
	}
	mutex_lock(&provider_lock);
	if (request.poisoned) {
		ret = -EUCLEAN;
	} else {
		ret = qcom_scm_qseecom_app_get_id("keymaster64", &app_id);
		if (!ret)
			ret = qkm_unwrap(&request, envelope, size, state->key);
	}
	if (request.poisoned) {
		if (!pinned) {
			__module_get(THIS_MODULE);
			pinned = true;
			pr_err("qcom_key_release: uncertain secure-world ownership; reboot required\n");
		}
	} else {
		memzero_explicit(request.buffer, QKM_BUFFER_SIZE);
	}
	mutex_unlock(&provider_lock);
	if (!ret)
		state->ready = true;
out:
	mutex_unlock(&state->lock);
	kfree_sensitive(envelope);
	if (ret)
		return ret;
	return size;
}

static ssize_t key_read(struct file *file, char __user *buffer, size_t size, loff_t *offset)
{
	struct key_file *state = file->private_data;
	ssize_t ret;

	mutex_lock(&state->lock);
	if (!state->ready) {
		ret = -ENODATA;
	} else {
		ret = simple_read_from_buffer(buffer, size, offset, state->key, sizeof(state->key));
		if (*offset >= sizeof(state->key))
			memzero_explicit(state->key, sizeof(state->key));
	}
	mutex_unlock(&state->lock);
	return ret;
}

static int key_release(struct inode *inode, struct file *file)
{
	kfree_sensitive(file->private_data);
	return 0;
}

static const struct file_operations key_ops = {
	.owner = THIS_MODULE,
	.open = key_open,
	.write = key_write,
	.read = key_read,
	.release = key_release,
};

static struct miscdevice key_device = {
	.minor = MISC_DYNAMIC_MINOR,
	.name = "qcom-keymaster-release",
	.fops = &key_ops,
	.mode = 0600,
};

static int __init qkm_release_init(void)
{
	const struct qcom_tzmem_pool_config config = {
		.initial_size = QKM_BUFFER_SIZE,
		.policy = QCOM_TZMEM_POLICY_STATIC,
	};
	int ret;

	if (!development_only)
		return -EPERM;
	if (!(of_machine_is_compatible("oneplus,instantnoodle") ||
	      of_machine_is_compatible("oneplus,instantnoodlet")) ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;
	pool = qcom_tzmem_pool_new(&config);
	if (IS_ERR(pool))
		return PTR_ERR(pool);
	request.buffer = qcom_tzmem_alloc(pool, QKM_BUFFER_SIZE, GFP_KERNEL);
	if (!request.buffer) {
		ret = -ENOMEM;
		goto free_pool;
	}
	request.send = provider_send;
	ret = misc_register(&key_device);
	if (!ret)
		return 0;
	qcom_tzmem_free(request.buffer);
free_pool:
	qcom_tzmem_pool_free(pool);
	return ret;
}

static void __exit qkm_release_exit(void)
{
	misc_deregister(&key_device);
	memzero_explicit(request.buffer, QKM_BUFFER_SIZE);
	qcom_tzmem_free(request.buffer);
	qcom_tzmem_pool_free(pool);
}

module_init(qkm_release_init);
module_exit(qkm_release_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Opt-in OnePlus 8 Keymaster envelope release for encrypted-boot development");

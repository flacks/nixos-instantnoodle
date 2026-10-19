// SPDX-License-Identifier: GPL-2.0-only
/* QSEECOM through the standard TEE client/supplicant ioctls.
 * ABI and cacheable SHM design adapted from wrobelda/linux qcom-qseecom-tee,
 * 662435b853d865d360507f5daee6ff309838c5ca, drivers/tee/qseecom/core.c.
 * Copyright (C) 2026 Dawid Wróbel <me@dawidwrobel.com>
 *
 * This adaptation uses checked SCM ownership outcomes, retains every object
 * after uncertain completion. Optional Keymaster references never own the app.
 * Only modified-32-bit commands are implemented. This is an opt-in module;
 * loading it creates devices but does not load firmware or register listeners.
 */
#define pr_fmt(fmt) KBUILD_MODNAME ": " fmt
#include <linux/atomic.h>
#include <linux/capability.h>
#include <linux/device.h>
#include <linux/firmware.h>
#include <linux/list.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/overflow.h>
#include <linux/slab.h>
#include <linux/tee_core.h>
#include <linux/tee_drv.h>
#include <linux/wait.h>
#include <linux/firmware/qcom/qcom_qseecom_lifecycle.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_tzmem.h>
#include "image.c"

#define QSEE_IMPL_ID 5
#define QSEE_MAX_XFER SZ_16M
#define QSEE_MAX_LISTENER SZ_1M
#define QSEE_TIMEOUT secs_to_jiffies(10)

struct qsee_context;
struct qsee_listener;
struct qsee_buffer {
	struct list_head node;
	struct qcom_tzmem_pool *pool;
	void *data;
	size_t size;
};
struct qsee_app {
	struct list_head node;
	char name[QSEE_MAX_NAME];
	u32 id;
	unsigned int users;
	bool owned;
};
struct qsee_session {
	struct list_head node;
	u32 id;
	struct qsee_app *app;
	struct qsee_listener *listener;
};
struct qsee_device {
	struct device *dev;
	struct tee_device *client, *priv;
	struct tee_shm_pool *shm_pool;
	/* Serializes load, invoke and last-session shutdown across contexts. */
	struct mutex apps_lock;
	struct list_head apps;
	/* Optional startup reservation, exclusively borrowed under apps_lock. */
	struct qsee_buffer *load_buffer;
	atomic_t recovery_required;
	struct mutex retained_lock;
	struct list_head retained_buffers, retained_listeners;
	/* Never hold this mutex while entering SCM. SCM callbacks take it. */
	struct mutex supp_lock;
	wait_queue_head_t wait;
	struct qsee_context *receiver;
	struct qsee_listener *request;
	bool pending, taken, answered;
	u32 cookie;
	int answer;
};
struct qsee_context {
	struct qsee_device *q;
	struct tee_context *tee;
	struct mutex lock;
	struct list_head sessions, retired;
	u32 next_id;
	bool privileged, closed;
	/* Protected by supp_lock; only closing the context retires this fault. */
	bool supp_broken;
};
struct qsee_listener {
	struct qcom_scm_qseecom_listener scm;
	struct list_head node;
	struct qsee_context *owner;
	struct tee_shm *shm;
	struct qsee_buffer *buffer;
	/* No mapped-buffer reuse after timeout or owner withdrawal. */
	bool disabled;
};
static struct qsee_device *qsee;
static bool recovery_required;
module_param(recovery_required, bool, 0444);
MODULE_PARM_DESC(recovery_required, "Resources retained; reboot before more TEE operations");
static bool allow_keymaster;
module_param(allow_keymaster, bool, 0444);
MODULE_PARM_DESC(allow_keymaster, "Allow privileged references to resident Keymaster; never load or stop it");
static unsigned long load_buffer_size;
module_param(load_buffer_size, ulong, 0444);
MODULE_PARM_DESC(load_buffer_size, "Bytes reserved at startup for serialized trusted-app loading; zero disables");

/* Failure metadata only: no buffers, app IDs, addresses or opaque result data. */
static void qsee_report_error(struct qsee_device *q, const char *operation,
			      int error, const struct qcom_scm_qseecom_outcome *out)
{
	if (!error)
		return;
	dev_err(q->dev, "operation=%s error=%d completion=%u transport=%d listener=%d result=0x%llx response_type=0x%llx\n",
		operation, error, (unsigned int)out->completion,
		out->transport_status, out->listener_status,
		(unsigned long long)out->result,
		(unsigned long long)out->response_type);
}

static void qsee_retain(struct qsee_device *q)
{
	if (!atomic_xchg(&q->recovery_required, 1)) {
		/* A live ioctl or listener pin already owns this module. */
		__module_get(THIS_MODULE);
		WRITE_ONCE(recovery_required, true);
		dev_err(q->dev, "uncertain ownership; retaining resources until reboot\n");
	}
}

static struct qsee_buffer *qsee_buffer_alloc(size_t size)
{
	struct qcom_tzmem_pool_config config = {
		.policy = QCOM_TZMEM_POLICY_STATIC,
	};
	struct qsee_buffer *b;

	if (!size || size > QSEE_MAX_XFER + SZ_4M + QSEE_MAX_IMAGE)
		return ERR_PTR(-EINVAL);
	b = kzalloc(sizeof(*b), GFP_KERNEL);
	if (!b)
		return ERR_PTR(-ENOMEM);
	b->size = PAGE_ALIGN(size);
	config.initial_size = b->size;
	config.max_size = b->size;
	b->pool = qcom_tzmem_pool_new(&config);
	if (IS_ERR(b->pool)) {
		int ret = PTR_ERR(b->pool);

		kfree(b);
		return ERR_PTR(ret);
	}
	b->data = qcom_tzmem_alloc(b->pool, b->size, GFP_KERNEL);
	if (!b->data) {
		qcom_tzmem_pool_free(b->pool);
		kfree(b);
		return ERR_PTR(-ENOMEM);
	}
	memset(b->data, 0, b->size);
	return b;
}

static void qsee_buffer_finish(struct qsee_device *q, struct qsee_buffer *b,
			       enum qcom_scm_qseecom_completion completion)
{
	if (completion == QCOM_QSEECOM_UNRESOLVED) {
		qsee_retain(q);
		mutex_lock(&q->retained_lock);
		list_add_tail(&b->node, &q->retained_buffers);
		mutex_unlock(&q->retained_lock);
		return;
	}
	memzero_explicit(b->data, b->size);
	qcom_tzmem_free(b->data);
	qcom_tzmem_pool_free(b->pool);
	kfree(b);
}

static void qsee_load_buffer_finish(struct qsee_device *q, struct qsee_buffer *b,
				    enum qcom_scm_qseecom_completion completion)
{
	lockdep_assert_held(&q->apps_lock);
	if (b == q->load_buffer) {
		if (completion != QCOM_QSEECOM_UNRESOLVED) {
			/* No firmware or prior caller's data survives between loads. */
			memzero_explicit(b->data, b->size);
			return;
		}
		/* The uncertain buffer belongs only to quarantine from now on. */
		q->load_buffer = NULL;
	}
	qsee_buffer_finish(q, b, completion);
}

/* mmap uses ordinary cacheable pages. Secure world sees only private copies. */
static int qsee_pool_alloc(struct tee_shm_pool *pool, struct tee_shm *shm,
			   size_t size, size_t align)
{
	int ret;

	if (!size || size > QSEE_MAX_XFER)
		return -EINVAL;
	ret = tee_dyn_shm_alloc_helper(shm, size, align, NULL);
	if (!ret)
		shm->flags &= ~TEE_SHM_DYNAMIC;
	return ret;
}
static void qsee_pool_free(struct tee_shm_pool *pool, struct tee_shm *shm)
{
	tee_dyn_shm_free_helper(shm, NULL);
}
static void qsee_pool_destroy(struct tee_shm_pool *pool)
{
	kfree(pool);
}
static const struct tee_shm_pool_ops qsee_pool_ops = {
	.alloc = qsee_pool_alloc, .free = qsee_pool_free,
	.destroy_pool = qsee_pool_destroy,
};

static int qsee_memref(struct tee_param *p, u32 want, void **va, size_t *size)
{
	struct tee_shm *shm;

	if (p->attr != want && p->attr != TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT)
		return -EINVAL;
	shm = p->u.memref.shm;
	if (!shm || !(shm->flags & TEE_SHM_POOL) || !p->u.memref.size ||
	    p->u.memref.size > tee_shm_get_size(shm) ||
	    p->u.memref.shm_offs > tee_shm_get_size(shm) - p->u.memref.size)
		return -EINVAL;
	*va = tee_shm_get_va(shm, p->u.memref.shm_offs);
	if (IS_ERR(*va))
		return PTR_ERR(*va);
	*size = p->u.memref.size;
	return 0;
}

static int qsee_name(struct tee_param *p, char name[QSEE_MAX_NAME])
{
	void *va;
	size_t size, i;
	int ret = qsee_memref(p, TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT, &va, &size);

	if (ret)
		return ret;
	if (size > QSEE_MAX_NAME)
		return -EINVAL;
	/* Snapshot once: mmap writers cannot race validation against strscpy. */
	memset(name, 0, QSEE_MAX_NAME);
	memcpy(name, va, size);
	if (!name[0] || !memchr(name, 0, size))
		return -EINVAL;
	for (i = 0; name[i]; i++)
		if (!((name[i] >= 'a' && name[i] <= 'z') ||
		      (name[i] >= 'A' && name[i] <= 'Z') ||
		      (name[i] >= '0' && name[i] <= '9') ||
		      name[i] == '_' || name[i] == '-'))
			return -EINVAL;
	return 0;
}

static struct qsee_session *qsee_session_find(struct qsee_context *c, u32 id)
{
	struct qsee_session *s;

	lockdep_assert_held(&c->lock);
	list_for_each_entry(s, &c->sessions, node)
		if (s->id == id)
			return s;
	return NULL;
}

static void qsee_app_put(struct qsee_device *q, struct qsee_app *app)
{
	struct qcom_scm_qseecom_outcome outcome = {};
	int ret;

	lockdep_assert_held(&q->apps_lock);
	if (--app->users)
		return;
	if (atomic_read(&q->recovery_required))
		return;
	if (app->owned) {
		ret = qcom_scm_qseecom_app_shutdown_checked(app->id, &outcome);
		qsee_report_error(q, "app-shutdown", ret, &outcome);
		if (ret) {
			qsee_retain(q);
			return;
		}
	}
	list_del(&app->node);
	kfree(app);
}

/* apps_lock held. The boot-owned app outlives these Linux session references. */
static int qsee_attach_keymaster(struct qsee_context *c, const char *name,
				struct qsee_app **result)
{
	struct qsee_app *app, *other;
	int ret;

	if (!allow_keymaster)
		return -EACCES;
	app = kzalloc_obj(*app);
	if (!app)
		return -ENOMEM;
	strscpy(app->name, name, sizeof(app->name));
	ret = qcom_scm_qseecom_app_get_id(app->name, &app->id);
	if (ret)
		goto free_app;
	if (!app->id) {
		ret = -EPROTO;
		goto free_app;
	}
	list_for_each_entry(other, &c->q->apps, node) {
		if (other->id == app->id) {
			ret = -EEXIST;
			goto free_app;
		}
	}
	app->users = 1;
	list_add_tail(&app->node, &c->q->apps);
	*result = app;
	return 0;
free_app:
	kfree(app);
	return ret;
}

/* apps_lock held. Entry allocation precedes loading; it cannot get lost. */
static int qsee_load(struct qsee_context *c, const char *name,
		      struct qsee_app **result)
{
	struct qsee_device *q = c->q;
	struct qcom_scm_qseecom_outcome outcome = {};
	struct qsee_image_layout layout;
	struct qsee_buffer *b;
	struct qsee_app *app, *other;
	const struct firmware *fw;
	char filename[QSEE_MAX_NAME + sizeof(".mdt")];
	phys_addr_t physical;
	size_t offset;
	int ret;

	app = kzalloc(sizeof(*app), GFP_KERNEL);
	if (!app)
		return -ENOMEM;
	app->owned = true;
	strscpy(app->name, name, sizeof(app->name));
	snprintf(filename, sizeof(filename), "%s.mdt", name);
	ret = request_firmware(&fw, filename, q->dev);
	if (ret)
		goto free_app;
	ret = qsee_image_layout(fw, &layout);
	if (ret)
		goto release_fw;
	/* Stock's image size includes MDT; checked transport also validates
	 * mdt + image size. Allocate and zero that extra extent explicitly.
	 */
	if (q->load_buffer &&
	    layout.packed_size + fw->size + SZ_4M <= q->load_buffer->size)
		b = q->load_buffer;
	else
		b = qsee_buffer_alloc(layout.packed_size + fw->size + SZ_4M);
	if (IS_ERR(b)) {
		ret = PTR_ERR(b);
		qsee_report_error(q, "app-load-alloc", ret, &outcome);
		goto release_fw;
	}
	physical = qcom_tzmem_to_phys(b->data);
	offset = ALIGN(physical, SZ_4M) - physical;
	ret = physical ? qsee_image_read(q->dev, fw, name, b->data + offset,
					 layout.packed_size) : -EINVAL;
	if (!ret) {
		ret = qcom_scm_qseecom_app_load_checked(b->data + offset, fw->size,
						 layout.packed_size, &outcome);
		qsee_report_error(q, "app-load", ret, &outcome);
	}
	qsee_load_buffer_finish(q, b, outcome.completion);
	if (outcome.completion == QCOM_QSEECOM_UNRESOLVED) {
		/* Even an unknown app ID owns a retained entry. */
		list_add_tail(&app->node, &q->apps);
		release_firmware(fw);
		return ret;
	}
	if (!ret) {
		app->id = outcome.app_id;
		list_for_each_entry(other, &q->apps, node) {
			if (other->id != app->id)
				continue;
			/* Do not evict an owned application on ID reuse. */
			qsee_retain(q);
			list_add_tail(&app->node, &q->apps);
			release_firmware(fw);
			return -EUCLEAN;
		}
		app->users = 1;
		list_add_tail(&app->node, &q->apps);
		*result = app;
		release_firmware(fw);
		return 0;
	}
release_fw:
	release_firmware(fw);
free_app:
	kfree(app);
	return ret;
}

/* Called under the SCM mutex. Only supp_lock is acquired here. */
static int qsee_listener_service(struct qcom_scm_qseecom_listener *scm)
{
	struct qsee_listener *l = container_of(scm, struct qsee_listener, scm);
	struct qsee_device *q = l->owner->q;
	void *mapped = tee_shm_get_va(l->shm, 0);
	long left;
	int answer;

	if (IS_ERR(mapped))
		return PTR_ERR(mapped);
	mutex_lock(&q->supp_lock);
	if (l->disabled || l->owner->closed || l->owner->supp_broken ||
	    q->receiver != l->owner ||
	    q->cookie == U32_MAX || atomic_read(&q->recovery_required)) {
		mutex_unlock(&q->supp_lock);
		return -EHOSTDOWN;
	}
	memcpy(mapped, l->buffer->data, l->scm.size);
	q->request = l;
	q->cookie++;
	q->taken = false;
	q->answered = false;
	q->answer = -EIO;
	WRITE_ONCE(q->pending, true);
	mutex_unlock(&q->supp_lock);
	wake_up_interruptible(&q->wait);
	left = wait_event_timeout(q->wait, READ_ONCE(q->answered), QSEE_TIMEOUT);
	mutex_lock(&q->supp_lock);
	answer = left ? q->answer : -ETIMEDOUT;
	if (!left) {
		l->disabled = true;
		l->owner->supp_broken = true;
		dev_warn(q->dev, "listener %u timed out; mapped buffer disabled\n", scm->id);
	}
	if (!answer)
		memcpy(l->buffer->data, mapped, l->scm.size);
	q->request = NULL;
	q->taken = false;
	WRITE_ONCE(q->pending, false);
	q->answered = false;
	mutex_unlock(&q->supp_lock);
	return answer;
}

static void qsee_listener_free(struct qsee_listener *l)
{
	tee_shm_put(l->shm);
	kfree(l);
}

static int qsee_listener_release(struct qsee_listener *l)
{
	struct qsee_context *c = l->owner;
	struct qsee_device *q = c->q;
	struct qcom_scm_qseecom_outcome outcome = {};
	int ret;

	mutex_lock(&q->supp_lock);
	l->disabled = true;
	if (q->request == l) {
		q->answer = -ESHUTDOWN;
		WRITE_ONCE(q->answered, true);
	}
	mutex_unlock(&q->supp_lock);
	wake_up(&q->wait);
	ret = qcom_scm_qseecom_listener_unregister_checked(&l->scm, &outcome);
	qsee_report_error(q, "listener-unregister", ret, &outcome);
	if (ret) {
		qsee_retain(q);
		mutex_lock(&q->retained_lock);
		list_add_tail(&l->node, &q->retained_listeners);
		mutex_unlock(&q->retained_lock);
		return ret;
	}
	qsee_buffer_finish(q, l->buffer, QCOM_QSEECOM_COMPLETED);
	l->buffer = NULL;
	/* supp_recv's output memref is serialized by core after our return.
	 * Keep this SHM reference until close_context (no ioctls in flight),
	 * including if another thread closes this listener session now.
	 */
	if (c->closed)
		qsee_listener_free(l);
	else
		list_add_tail(&l->node, &c->retired);
	return 0;
}

static int qsee_register(struct qsee_context *c, struct tee_param *p,
			  struct qsee_listener **result)
{
	struct qsee_listener *l;
	struct tee_shm *shm;
	struct qcom_scm_qseecom_outcome outcome = {};
	size_t size;
	void *mapped;
	bool claimed;
	int ret;

	if (p[0].attr != TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT ||
	    !p[0].u.value.a || p[0].u.value.a > U32_MAX ||
	    p[0].u.value.b || p[0].u.value.c || p[1].u.memref.shm_offs)
		return -EINVAL;
	ret = qsee_memref(&p[1], TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT, &mapped, &size);
	if (ret)
		return ret;
	if (size > QSEE_MAX_LISTENER || !IS_ALIGNED(size, PAGE_SIZE))
		return -EINVAL;
	shm = tee_shm_get_from_id(c->tee, tee_shm_get_id(p[1].u.memref.shm));
	if (IS_ERR(shm))
		return PTR_ERR(shm);
	l = kzalloc(sizeof(*l), GFP_KERNEL);
	if (!l) {
		tee_shm_put(shm);
		return -ENOMEM;
	}
	l->shm = shm;
	l->owner = c;
	l->buffer = qsee_buffer_alloc(size);
	if (IS_ERR(l->buffer)) {
		ret = PTR_ERR(l->buffer);
		qsee_listener_free(l);
		return ret;
	}
	l->scm = (struct qcom_scm_qseecom_listener) {
		.id = p[0].u.value.a, .buffer = l->buffer->data, .size = size,
		.service = qsee_listener_service, .owner = THIS_MODULE,
	};
	/* Claim the serving context before the daemon announces readiness.
	 * App startup may request storage before its first SUPPL_RECV.
	 */
	mutex_lock(&c->q->supp_lock);
	claimed = !c->q->receiver;
	ret = c->supp_broken ? -EHOSTDOWN :
		c->q->receiver && c->q->receiver != c ? -EBUSY : 0;
	if (!ret)
		c->q->receiver = c;
	mutex_unlock(&c->q->supp_lock);
	if (!ret) {
		ret = qcom_scm_qseecom_listener_register_checked(&l->scm, &outcome);
		qsee_report_error(c->q, "listener-register", ret, &outcome);
	}
	if (outcome.completion == QCOM_QSEECOM_UNRESOLVED) {
		l->disabled = true;
		qsee_retain(c->q);
		mutex_lock(&c->q->retained_lock);
		list_add_tail(&l->node, &c->q->retained_listeners);
		mutex_unlock(&c->q->retained_lock);
		return ret;
	}
	if (ret) {
		if (claimed) {
			mutex_lock(&c->q->supp_lock);
			c->q->receiver = NULL;
			mutex_unlock(&c->q->supp_lock);
		}
		qsee_buffer_finish(c->q, l->buffer, outcome.completion);
		qsee_listener_free(l);
		return ret;
	}
	*result = l;
	return 0;
}

static int qsee_open_session(struct tee_context *ctx,
			     struct tee_ioctl_open_session_arg *arg,
			     struct tee_param *p)
{
	struct qsee_context *c = ctx->data;
	struct qsee_device *q = c->q;
	struct qsee_session *s;
	struct qsee_app *app;
	char name[QSEE_MAX_NAME];
	int ret = -EINVAL;

	if (memchr_inv(arg->uuid, 0, TEE_IOCTL_UUID_LEN) || !arg->num_params)
		return -EINVAL;
	mutex_lock(&c->lock);
	if (c->closed || atomic_read(&q->recovery_required)) {
		ret = -EHOSTDOWN;
		goto unlock;
	}
	if (c->next_id == U32_MAX) {
		ret = -EOVERFLOW;
		goto unlock;
	}
	s = kzalloc(sizeof(*s), GFP_KERNEL);
	if (!s) {
		ret = -ENOMEM;
		goto unlock;
	}
	if (c->privileged && arg->num_params == 2) {
		ret = qsee_register(c, p, &s->listener);
	} else if (arg->num_params == 1) {
		ret = qsee_name(p, name);
		if (ret)
			goto free_session;
		mutex_lock(&q->apps_lock);
		if (atomic_read(&q->recovery_required)) {
			ret = -EHOSTDOWN;
			goto unlock_apps;
		}
		list_for_each_entry(app, &q->apps, node) {
			if (strcmp(name, app->name))
				continue;
			if (app->users == UINT_MAX) {
				ret = -EOVERFLOW;
				goto unlock_apps;
			}
			app->users++;
			s->app = app;
			ret = 0;
			goto unlock_apps;
		}
		if (!c->privileged)
			ret = -ENOENT;
		else if (!strcmp(name, "keymaster") || !strcmp(name, "keymaster64"))
			ret = qsee_attach_keymaster(c, name, &s->app);
		else
			ret = qsee_load(c, name, &s->app);
unlock_apps:
		mutex_unlock(&q->apps_lock);
	}
free_session:
	if (ret) {
		kfree(s);
		goto unlock;
	}
	s->id = ++c->next_id;
	list_add_tail(&s->node, &c->sessions);
	arg->session = s->id;
	arg->ret = 0;
	arg->ret_origin = 0;
unlock:
	mutex_unlock(&c->lock);
	return ret;
}

static void qsee_session_release(struct qsee_context *c, struct qsee_session *s)
{
	list_del(&s->node);
	if (s->listener)
		qsee_listener_release(s->listener);
	else {
		mutex_lock(&c->q->apps_lock);
		qsee_app_put(c->q, s->app);
		mutex_unlock(&c->q->apps_lock);
	}
	kfree(s);
}
static int qsee_close_session(struct tee_context *ctx, u32 id)
{
	struct qsee_context *c = ctx->data;
	struct qsee_session *s;

	mutex_lock(&c->lock);
	s = qsee_session_find(c, id);
	if (s)
		qsee_session_release(c, s);
	mutex_unlock(&c->lock);
	return s ? 0 : -EINVAL;
}

static int qsee_invoke(struct tee_context *ctx, struct tee_ioctl_invoke_arg *arg,
			struct tee_param *p)
{
	struct qsee_context *c = ctx->data;
	struct qsee_device *q = c->q;
	struct qsee_session *s;
	struct qsee_buffer *b;
	struct qcom_scm_qseecom_outcome outcome = {};
	struct qcom_scm_qseecom_ref32 refs[QCOM_QSEECOM_MAX_REFS] = {};
	void *va[2 + QCOM_QSEECOM_MAX_REFS];
	size_t size[2 + QCOM_QSEECOM_MAX_REFS], off[2 + QCOM_QSEECOM_MAX_REFS];
	size_t total = PAGE_SIZE; /* separate whitelist page */
	unsigned int n, i, count;
	int ret;

	if (arg->func || arg->num_params < 2 || arg->num_params % 2 ||
	    arg->num_params > 2 + 2 * QCOM_QSEECOM_MAX_REFS)
		return -EINVAL;
	n = (arg->num_params - 2) / 2;
	count = 2 + n;
	for (i = 0; i < count; i++) {
		unsigned int pi = i < 2 ? i : 2 * i - 1;
		u32 attr = i == 0 ? TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT :
			i == 1 ? TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_OUTPUT :
			TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT;

		ret = qsee_memref(&p[pi], attr, &va[i], &size[i]);
		if (ret)
			return ret;
		/* G5 writes its status into the request envelope. Preserve an
		 * exact request/response alias through the private TZ copy, as
		 * the checked command ABI does. Distinct extents stay separate.
		 */
		if (i == 1 && p[0].u.memref.shm == p[1].u.memref.shm &&
		    p[0].u.memref.shm_offs == p[1].u.memref.shm_offs &&
		    size[0] == size[1]) {
			off[1] = off[0];
			continue;
		}
		if (size[i] > QSEE_MAX_XFER ||
		    total > QSEE_MAX_XFER - PAGE_ALIGN(size[i]))
			return -E2BIG;
		off[i] = total;
		total += PAGE_ALIGN(size[i]);
		if (i < 2)
			continue;
		/* The checked ABI does not silently truncate 64-bit pointers. */
		if (p[pi - 1].attr != TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT ||
		    p[pi - 1].u.value.b != sizeof(u32) || p[pi - 1].u.value.c ||
		    size[0] < sizeof(u32) ||
		    p[pi - 1].u.value.a > size[0] - sizeof(u32))
			return -EINVAL;
		refs[i - 2].offset = p[pi - 1].u.value.a;
		refs[i - 2].size = size[i];
	}
	mutex_lock(&c->lock);
	s = qsee_session_find(c, arg->session);
	if (!s || !s->app) {
		ret = -EINVAL;
		goto unlock_context;
	}
	mutex_lock(&q->apps_lock);
	if (atomic_read(&q->recovery_required)) {
		ret = -EHOSTDOWN;
		goto unlock_apps;
	}
	b = qsee_buffer_alloc(total);
	if (IS_ERR(b)) {
		ret = PTR_ERR(b);
		goto unlock_apps;
	}
	memcpy(b->data + off[0], va[0], size[0]);
	for (i = 2; i < count; i++) {
		memcpy(b->data + off[i], va[i], size[i]);
		refs[i - 2].buffer = b->data + off[i];
	}
	ret = qcom_scm_qseecom_app_send_mod32_checked(s->app->id,
		b->data + off[0], size[0], b->data + off[1], size[1],
		b->data, refs, n, &outcome);
	qsee_report_error(q, "app-send", ret, &outcome);
	if (!ret) {
		for (i = 1; i < count; i++)
			memcpy(va[i], b->data + off[i], size[i]);
		arg->ret = 0;
		arg->ret_origin = 0;
	}
	qsee_buffer_finish(q, b, outcome.completion);
unlock_apps:
	mutex_unlock(&q->apps_lock);
unlock_context:
	mutex_unlock(&c->lock);
	return ret;
}

static int qsee_recv(struct tee_context *ctx, u32 *func, u32 *num,
		      struct tee_param *p)
{
	struct qsee_context *c = ctx->data;
	struct qsee_device *q = c->q;
	unsigned int i;
	bool invalid = *num < 2;

	/* TEE core only kfree()s this array after supp_recv. Consume all
	 * input SHM references, even on the early error paths.
	 */
	for (i = 0; i < *num; i++) {
		if (p[i].attr != TEE_IOCTL_PARAM_ATTR_TYPE_NONE)
			invalid = true;
		if (tee_param_is_memref(&p[i]) && p[i].u.memref.shm)
			tee_shm_put(p[i].u.memref.shm);
	}
	if (invalid)
		return -EINVAL;
	for (;;) {
		mutex_lock(&q->supp_lock);
		if (c->supp_broken || atomic_read(&q->recovery_required)) {
			mutex_unlock(&q->supp_lock);
			return -EHOSTDOWN;
		}
		if (q->receiver != c) {
			mutex_unlock(&q->supp_lock);
			return -EPERM;
		}
		if (q->request && !q->taken && !q->request->disabled) {
			q->taken = true;
			WRITE_ONCE(q->pending, false);
			*func = q->request->scm.id;
			*num = 2;
			p[0] = (struct tee_param) {
				.attr = TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_INPUT,
				.u.value.a = q->cookie,
			};
			p[1] = (struct tee_param) {
				.attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INOUT,
				.u.memref.shm = q->request->shm,
				.u.memref.size = q->request->scm.size,
			};
			mutex_unlock(&q->supp_lock);
			return 0;
		}
		mutex_unlock(&q->supp_lock);
		if (wait_event_interruptible(q->wait, READ_ONCE(q->pending)))
			return -ERESTARTSYS;
	}
}

static int qsee_send(struct tee_context *ctx, u32 status, u32 num,
		      struct tee_param *p)
{
	struct qsee_context *c = ctx->data;
	struct qsee_device *q = c->q;
	int ret = 0;

	if (num != 1 || p[0].attr != TEE_IOCTL_PARAM_ATTR_TYPE_VALUE_OUTPUT ||
	    p[0].u.value.b || p[0].u.value.c)
		return -EINVAL;
	mutex_lock(&q->supp_lock);
	if (q->receiver != c)
		ret = -EPERM;
	else if (!q->request || !q->taken || q->answered || q->request->disabled ||
		 p[0].u.value.a != q->cookie)
		ret = -ESTALE;
	else {
		q->answer = status ? -EIO : 0;
		WRITE_ONCE(q->answered, true);
	}
	mutex_unlock(&q->supp_lock);
	if (!ret)
		wake_up(&q->wait);
	return ret;
}

static int qsee_open(struct tee_context *ctx)
{
	struct qsee_context *c;

	/* Initial development policy: both raw-TA endpoints require host admin.
	 * This is not a biometric authentication/authorization policy.
	 */
	if (!capable(CAP_SYS_ADMIN))
		return -EPERM;
	c = kzalloc(sizeof(*c), GFP_KERNEL);
	if (!c)
		return -ENOMEM;
	c->q = tee_get_drvdata(ctx->teedev);
	c->tee = ctx;
	c->privileged = ctx->teedev == c->q->priv;
	mutex_init(&c->lock);
	INIT_LIST_HEAD(&c->sessions);
	INIT_LIST_HEAD(&c->retired);
	ctx->data = c;
	return 0;
}

static void qsee_close_context(struct tee_context *ctx)
{
	struct qsee_context *c = ctx->data;
	struct qsee_device *q = c->q;
	struct qsee_session *s, *next;
	struct qsee_listener *l, *lnext;

	if (c->closed)
		return;
	mutex_lock(&q->supp_lock);
	c->closed = true;
	if (q->receiver == c)
		q->receiver = NULL;
	if (q->request && q->request->owner == c) {
		q->answer = -ESHUTDOWN;
		WRITE_ONCE(q->answered, true);
	}
	mutex_unlock(&q->supp_lock);
	wake_up(&q->wait);
	/* No ioctl remains on a closing file. Breaking listener->SHM->context
	 * cycles here is necessary; waiting until release would leak them.
	 */
	list_for_each_entry_safe(s, next, &c->sessions, node)
		qsee_session_release(c, s);
	list_for_each_entry_safe(l, lnext, &c->retired, node) {
		list_del(&l->node);
		qsee_listener_free(l);
	}
}
static void qsee_release(struct tee_context *ctx)
{
	struct qsee_context *c = ctx->data;

	qsee_close_context(ctx);
	kfree(c);
	ctx->data = NULL;
}
static void qsee_version(struct tee_device *dev, struct tee_ioctl_version_data *v)
{
	*v = (struct tee_ioctl_version_data) { .impl_id = QSEE_IMPL_ID };
}
static const struct tee_driver_ops qsee_client_ops = {
	.get_version = qsee_version, .open = qsee_open,
	.close_context = qsee_close_context, .release = qsee_release,
	.open_session = qsee_open_session, .close_session = qsee_close_session,
	.invoke_func = qsee_invoke,
};
static const struct tee_driver_ops qsee_priv_ops = {
	.get_version = qsee_version, .open = qsee_open,
	.close_context = qsee_close_context, .release = qsee_release,
	.open_session = qsee_open_session, .close_session = qsee_close_session,
	.supp_recv = qsee_recv, .supp_send = qsee_send,
};
static const struct tee_desc qsee_client_desc = {
	.name = "qseecom-checked-client", .ops = &qsee_client_ops, .owner = THIS_MODULE,
};
static const struct tee_desc qsee_priv_desc = {
	.name = "qseecom-checked-supp", .ops = &qsee_priv_ops, .owner = THIS_MODULE,
	.flags = TEE_DESC_PRIVILEGED,
};

static int __init qsee_init(void)
{
	int ret;

	qsee = kzalloc(sizeof(*qsee), GFP_KERNEL);
	if (!qsee)
		return -ENOMEM;
	qsee->dev = root_device_register("qseecom-checked");
	if (IS_ERR(qsee->dev)) {
		ret = PTR_ERR(qsee->dev);
		goto free_q;
	}
	mutex_init(&qsee->apps_lock);
	mutex_init(&qsee->retained_lock);
	mutex_init(&qsee->supp_lock);
	INIT_LIST_HEAD(&qsee->apps);
	INIT_LIST_HEAD(&qsee->retained_buffers);
	INIT_LIST_HEAD(&qsee->retained_listeners);
	init_waitqueue_head(&qsee->wait);
	if (load_buffer_size) {
		qsee->load_buffer = qsee_buffer_alloc(load_buffer_size);
		if (IS_ERR(qsee->load_buffer)) {
			ret = PTR_ERR(qsee->load_buffer);
			goto unregister_root;
		}
	}
	qsee->shm_pool = kzalloc(sizeof(*qsee->shm_pool), GFP_KERNEL);
	if (!qsee->shm_pool) {
		ret = -ENOMEM;
		goto free_load_buffer;
	}
	qsee->shm_pool->ops = &qsee_pool_ops;
	qsee->client = tee_device_alloc(&qsee_client_desc, qsee->dev, qsee->shm_pool, qsee);
	if (IS_ERR(qsee->client)) {
		ret = PTR_ERR(qsee->client);
		goto free_pool;
	}
	qsee->priv = tee_device_alloc(&qsee_priv_desc, qsee->dev, qsee->shm_pool, qsee);
	if (IS_ERR(qsee->priv)) {
		ret = PTR_ERR(qsee->priv);
		goto unregister_client;
	}
	ret = tee_device_register(qsee->client);
	if (!ret)
		ret = tee_device_register(qsee->priv);
	if (!ret)
		return 0;
	tee_device_unregister(qsee->priv);
unregister_client:
	tee_device_unregister(qsee->client);
free_pool:
	tee_shm_pool_free(qsee->shm_pool);
free_load_buffer:
	if (qsee->load_buffer)
		qsee_buffer_finish(qsee, qsee->load_buffer, QCOM_QSEECOM_COMPLETED);
unregister_root:
	root_device_unregister(qsee->dev);
free_q:
	kfree(qsee);
	return ret;
}
static void __exit qsee_exit(void)
{
	/* Open files and registered listeners pin the module. Any unresolved
	 * operation adds a permanent pin; ordinary unload cannot reach here.
	 * There is no platform unbind path that could bypass these lifetimes.
	 */
	tee_device_unregister(qsee->priv);
	tee_device_unregister(qsee->client);
	tee_shm_pool_free(qsee->shm_pool);
	if (qsee->load_buffer)
		qsee_buffer_finish(qsee, qsee->load_buffer, QCOM_QSEECOM_COMPLETED);
	root_device_unregister(qsee->dev);
	kfree(qsee);
}
module_init(qsee_init);
module_exit(qsee_exit);
MODULE_DESCRIPTION("Checked QSEECOM TEE client and filesystem bridge");
MODULE_LICENSE("GPL");

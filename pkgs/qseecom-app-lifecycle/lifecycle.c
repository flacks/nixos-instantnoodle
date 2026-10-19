// SPDX-License-Identifier: GPL-2.0-only
/* Included in qcom_scm.c, inside CONFIG_QCOM_QSEECOM. This extends the
 * existing serialized transport; it never issues a private/raw SMC.
 * Stock OnePlus ABI: cad09e061ef6, drivers/misc/qseecom.c and qseecomi.h.
 */
#include <linux/dma-mapping.h>
#include <linux/jiffies.h>
#include <linux/module.h>
#include <linux/overflow.h>
#include <linux/string.h>
#include <linux/unaligned.h>
#include <linux/firmware/qcom/qcom_qseecom_lifecycle.h>

/* There is deliberately no reset parameter: recovery requires a fresh boot. */
module_param_named(qseecom_recovery_required, qcom_scm_qseecom_quarantined, bool, 0444);
MODULE_PARM_DESC(qseecom_recovery_required, "Unresolved QSEECOM lifecycle request requires reboot");

/* The call mutex serializes registration, dispatch and withdrawal. */
#define QSEECOM_CHECKED_LISTENERS 16
#define QSEECOM_CHECKED_ROUNDS 256
static struct qcom_scm_qseecom_listener *qseecom_listeners[QSEECOM_CHECKED_LISTENERS];

static int qseecom_listener_slot(u32 id)
{
	unsigned int i;

	lockdep_assert_held(&qcom_scm_qseecom_call_lock);
	for (i = 0; i < QSEECOM_CHECKED_LISTENERS; i++)
		if (qseecom_listeners[i] && qseecom_listeners[i]->id == id)
			return i;
	return -ENOENT;
}

/* Return the final raw reply to the ownership classifier below. A timeout,
 * unknown service, malformed response or unfinished exchange never becomes
 * permission to free memory. Unknown listeners are not acknowledged.
 */
static int qseecom_exchange_locked(const struct qcom_scm_desc *desc,
		struct qcom_scm_qseecom_resp *response, bool callbacks, int *listener_status)
{
	unsigned long deadline = jiffies + msecs_to_jiffies(30000);
	struct qcom_scm_desc reply = {
		.owner = QSEECOM_TZ_OWNER_QSEE_OS,
		.svc = 2, /* QSEECOM_TZ_SVC_LISTENER */
		.cmd = 3, /* TZ_OS_LISTENER_RESPONSE */
		.arginfo = QCOM_SCM_ARGS(2),
	};
	struct qcom_scm_qseecom_listener *listener;
	unsigned int rounds = 0;
	int ret, slot;

	lockdep_assert_held(&qcom_scm_qseecom_call_lock);
	dma_wmb();
	ret = __qcom_scm_qseecom_call(desc, response);
	dma_rmb();
	while (!ret && callbacks && response->result == QSEECOM_RESULT_INCOMPLETE) {
		if (response->resp_type != QSEECOM_SCM_RES_QSEOS_LISTENER_ID ||
		    !response->data || response->data > U32_MAX) {
			*listener_status = -EPROTO;
			break;
		}
		if (++rounds > QSEECOM_CHECKED_ROUNDS || time_after_eq(jiffies, deadline)) {
			*listener_status = -ETIMEDOUT;
			break;
		}
		slot = qseecom_listener_slot(response->data);
		if (slot < 0) {
			*listener_status = -ENOENT;
			break;
		}
		listener = qseecom_listeners[slot];
		reply.args[0] = listener->id;
		/* Every nonzero provider result maps to the wire failure value. */
		reply.args[1] = listener->service(listener) ? 1 : 0;
		dma_wmb();
		ret = __qcom_scm_qseecom_call(&reply, response);
		dma_rmb();
	}
	return ret;
}

static int qcom_scm_qseecom_lifecycle_call_locked(const struct qcom_scm_desc *desc,
					bool loading, bool callbacks,
					struct qcom_scm_qseecom_outcome *out)
{
	struct qcom_scm_qseecom_resp response = {};
	int ret;

	lockdep_assert_held(&qcom_scm_qseecom_call_lock);
	if (qcom_scm_qseecom_quarantined) {
		ret = -EHOSTDOWN;
		goto done;
	}

	/* Once submitted, only an understood terminal response releases memory.
	 * Error status alone does not prove that TZ has stopped using the image.
	 */
	out->completion = QCOM_QSEECOM_UNRESOLVED;
	out->transport_status = qseecom_exchange_locked(desc, &response, callbacks,
						     &out->listener_status);
	out->result = response.result;
	out->response_type = response.resp_type;
	out->data = response.data;
	if (out->transport_status || out->listener_status)
		goto quarantine;
	if (response.result == QSEECOM_RESULT_FAILURE) {
		out->completion = QCOM_QSEECOM_COMPLETED;
		ret = -EIO;
		goto done;
	}
	if (response.result != QSEECOM_RESULT_SUCCESS)
		goto quarantine;
	if (loading) {
		if (response.resp_type != QSEECOM_SCM_RES_APP_ID ||
		    !response.data || response.data > U32_MAX)
			goto quarantine;
		out->app_id = response.data;
	}
	out->completion = QCOM_QSEECOM_COMPLETED;
	ret = 0;
	goto done;

quarantine:
	/* The client retains its pool and hardware ownership until recovery.
	 */
	qcom_scm_qseecom_quarantined = true;
	pr_err("qseecom: unresolved lifecycle call; retain memory and reboot\n");
	ret = -EUCLEAN;
done:
	return ret;
}

static int qcom_scm_qseecom_lifecycle_call(const struct qcom_scm_desc *desc,
					bool loading,
					struct qcom_scm_qseecom_outcome *out)
{
	int ret;

	mutex_lock(&qcom_scm_qseecom_call_lock);
	ret = qcom_scm_qseecom_lifecycle_call_locked(desc, loading, true, out);
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}

/**
 * qcom_scm_qseecom_app_load_checked() - Load a signed QSEE application
 * @image: Packed MDT plus every numbered segment, in contiguous TZ memory.
 * @mdt_size: MDT byte length, bounded by @image_size and the stock u32 ABI.
 * @image_size: Total packed byte length, bounded by the stock u32 ABI.
 * @outcome: Mandatory completion/ownership result, initialized on every call.
 *
 * Caller must own and initialize mdt_size + image_size bytes, and keep that
 * entire range valid throughout the call. The OnePlus 8 firmware's start
 * handler validates this sum even though the stock image_size already includes
 * the MDT. Additional staging bytes must be zero; wire lengths stay unchanged.
 * On UNRESOLVED it must retain the allocation and pool until reboot. This API
 * neither assembles images nor loads common libraries or listener services.
 * Loading executes signed application startup; it is not a passive lookup.
 *
 * Return: 0 with a valid app ID on success; -EIO for a terminal rejection;
 * -EUCLEAN for unresolved completion; -EHOSTDOWN if recovery is already needed;
 * -EINVAL for a rejected input, without submitting a call.
 */
int qcom_scm_qseecom_app_load_checked(void *image, size_t mdt_size,
				    size_t image_size,
				    struct qcom_scm_qseecom_outcome *outcome)
{
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_QSEE_OS,
		.svc = QSEECOM_TZ_SVC_APP_MGR,
		.cmd = 1, /* QSEOS_APP_START_COMMAND */
		.arginfo = QCOM_SCM_ARGS(3),
	};
	phys_addr_t first, last;
	size_t checked_size;
	unsigned long end;

	if (!outcome)
		return -EINVAL;
	*outcome = (struct qcom_scm_qseecom_outcome){};
	if (!image || !mdt_size || mdt_size > image_size || image_size > U32_MAX ||
	    check_add_overflow(mdt_size, image_size, &checked_size) ||
	    check_add_overflow((unsigned long)image, checked_size - 1, &end))
		return -EINVAL;
	first = qcom_tzmem_to_phys(image);
	if (!first || !IS_ALIGNED(first, PAGE_SIZE) ||
	    check_add_overflow(first, checked_size - 1, &last) ||
	    qcom_tzmem_to_phys((void *)end) != last)
		return -EINVAL;
	desc.args[0] = mdt_size;
	desc.args[1] = image_size;
	desc.args[2] = first;
	return qcom_scm_qseecom_lifecycle_call(&desc, true, outcome);
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_app_load_checked);

/**
 * qcom_scm_qseecom_app_shutdown_checked() - Unload an application owned by caller
 * @app_id: Nonzero ID of an app the caller loaded and has exclusively quiesced.
 * @outcome: Mandatory completion/ownership result, initialized on every call.
 *
 * The caller must not unload an application merely because lookup found it.
 * A completed rejection leaves the application's ownership with the caller.
 * An unresolved result requires preserving all app resources until reboot.
 * Return: Same completion/error convention as the checked load operation.
 */
int qcom_scm_qseecom_app_shutdown_checked(u32 app_id,
					struct qcom_scm_qseecom_outcome *outcome)
{
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_QSEE_OS,
		.svc = QSEECOM_TZ_SVC_APP_MGR,
		.cmd = 2, /* QSEOS_APP_SHUTDOWN_COMMAND */
		.arginfo = QCOM_SCM_ARGS(1),
		.args = { app_id },
	};

	if (!outcome)
		return -EINVAL;
	*outcome = (struct qcom_scm_qseecom_outcome){};
	if (!app_id)
		return -EINVAL;
	return qcom_scm_qseecom_lifecycle_call(&desc, false, outcome);
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_app_shutdown_checked);

/* Feature 15, version >= 1.0.0, follows the installed OnePlus driver.
 * This value-only information call does not submit an application buffer.
 */
static int qcom_scm_qseecom_whitelist_version_locked(u32 *version)
{
	const struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_SIP,
		.svc = QSEECOM_TZ_SVC_INFO,
		.cmd = QSEECOM_TZ_CMD_INFO_VERSION,
		.arginfo = QCOM_SCM_ARGS(1),
		.args = { 15 },
	};
	struct qcom_scm_qseecom_resp res = {};
	int ret;

	lockdep_assert_held(&qcom_scm_qseecom_call_lock);
	*version = 0;
	ret = __qcom_scm_qseecom_call(&desc, &res);
	if (ret)
		return ret;
	/* Stock treats the version as a signed 32-bit value. Do not interpret
	 * an encoded negative error as a very new supported feature version.
	 */
	if (res.result > (U32_MAX >> 1))
		return -EINVAL;
	*version = res.result;
	return 0;
}

int qcom_scm_qseecom_whitelist_version(u32 *version)
{
	int ret;

	if (!version)
		return -EINVAL;
	mutex_lock(&qcom_scm_qseecom_call_lock);
	ret = qcom_scm_qseecom_whitelist_version_locked(version);
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_whitelist_version);

struct qcom_qseecom_range {
	phys_addr_t first, last;
};

/* This checks mapping/overflow, not ownership of arbitrary kernel pointers.
 * The caller owns and initializes the entire contiguous allocation.
 */
static bool qcom_qseecom_range(void *buffer, size_t size,
			      struct qcom_qseecom_range *range)
{
	unsigned long end;

	if (!buffer || !size || size > U32_MAX ||
	    check_add_overflow((unsigned long)buffer, size - 1, &end))
		return false;
	range->first = qcom_tzmem_to_phys(buffer);
	return range->first &&
	       !check_add_overflow(range->first, size - 1, &range->last) &&
	       qcom_tzmem_to_phys((void *)end) == range->last;
}

static bool qcom_qseecom_overlap(const struct qcom_qseecom_range *a,
				const struct qcom_qseecom_range *b)
{
	return a->first <= b->last && b->first <= a->last;
}

int qcom_scm_qseecom_listener_register_checked(
		struct qcom_scm_qseecom_listener *listener,
		struct qcom_scm_qseecom_outcome *outcome)
{
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_QSEE_OS,
		.svc = 2,
		.cmd = 1, /* TZ_OS_REGISTER_LISTENER */
		.arginfo = QCOM_SCM_ARGS(3, QCOM_SCM_VAL, QCOM_SCM_RW, QCOM_SCM_VAL),
	};
	struct qcom_qseecom_range range, existing;
	int ret, slot = -1;
	unsigned int i;

	if (!outcome)
		return -EINVAL;
	*outcome = (struct qcom_scm_qseecom_outcome){};
	if (!listener || !listener->id || !listener->service ||
	    !qcom_qseecom_range(listener->buffer, listener->size, &range) ||
	    !IS_ALIGNED(range.first, PAGE_SIZE))
		return -EINVAL;

	mutex_lock(&qcom_scm_qseecom_call_lock);
	ret = -EHOSTDOWN;
	if (qcom_scm_qseecom_quarantined)
		goto unlock;
	for (i = 0; i < QSEECOM_CHECKED_LISTENERS; i++) {
		if (!qseecom_listeners[i]) {
			if (slot < 0)
				slot = i;
			continue;
		}
		ret = -EEXIST;
		if (qseecom_listeners[i] == listener ||
		    qseecom_listeners[i]->id == listener->id)
			goto unlock;
		ret = -EINVAL;
		if (!qcom_qseecom_range(qseecom_listeners[i]->buffer,
			qseecom_listeners[i]->size, &existing) ||
		    qcom_qseecom_overlap(&range, &existing))
			goto unlock;
	}
	ret = -ENOSPC;
	if (slot < 0)
		goto unlock;
	ret = -ENODEV;
	if (!try_module_get(listener->owner))
		goto unlock;
	desc.args[0] = listener->id;
	desc.args[1] = range.first;
	desc.args[2] = listener->size;
	ret = qcom_scm_qseecom_lifecycle_call_locked(&desc, false, false, outcome);
	if (!ret || outcome->completion == QCOM_QSEECOM_UNRESOLVED)
		qseecom_listeners[slot] = listener;
	else
		module_put(listener->owner);
unlock:
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_listener_register_checked);

int qcom_scm_qseecom_listener_unregister_checked(
		struct qcom_scm_qseecom_listener *listener,
		struct qcom_scm_qseecom_outcome *outcome)
{
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_QSEE_OS,
		.svc = 2,
		.cmd = 2, /* TZ_OS_DEREGISTER_LISTENER */
		.arginfo = QCOM_SCM_ARGS(1),
	};
	int ret, slot;

	if (!outcome)
		return -EINVAL;
	*outcome = (struct qcom_scm_qseecom_outcome){};
	if (!listener || !listener->id)
		return -EINVAL;
	mutex_lock(&qcom_scm_qseecom_call_lock);
	slot = qseecom_listener_slot(listener->id);
	ret = -ENOENT;
	if (slot < 0 || qseecom_listeners[slot] != listener)
		goto unlock;
	desc.args[0] = listener->id;
	ret = qcom_scm_qseecom_lifecycle_call_locked(&desc, false, false, outcome);
	if (!ret) {
		qseecom_listeners[slot] = NULL;
		module_put(listener->owner);
	}
unlock:
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_listener_unregister_checked);

/**
 * qcom_scm_qseecom_app_send_mod32_checked() - Send with contiguous nested buffers
 * @app_id: Loaded application exclusively owned/quiesced by the caller.
 * @request: Initialized TZ request allocation; pointer fields are patched here.
 * @request_size: Complete request extent, bounded by the stock u32 ABI.
 * @response: Initialized TZ response allocation; may exactly alias @request.
 * @response_size: Complete response extent, bounded by the stock u32 ABI.
 * @whitelist: Caller-owned TZ allocation of QCOM_QSEECOM_WHITELIST_SIZE bytes.
 * @refs: Stable kernel metadata describing separate initialized TZ allocations.
 * @num_refs: Number of entries in @refs, at most QCOM_QSEECOM_MAX_REFS.
 * @outcome: Separate kernel metadata receiving completion/ownership details.
 *
 * Each reference fills one little-endian u32 pointer field and one stock
 * whitelist entry. No scatter lists or 64-bit pointer fields are accepted.
 * The caller must zero any app-specific high word beside a u32 pointer.
 * Request/response may exactly alias; all other extents and pointer fields
 * must be disjoint. Every referenced allocation must remain below 4 GiB.
 *
 * Input validation happens before any mutation or SCM query. Feature support
 * is then queried under the same global lock as command submission. An
 * unsupported feature is rejected without a legacy-command fallback. The
 * whitelist is zeroed and all pointers patched only after every check passes.
 *
 * On UNRESOLVED, retain request, response, whitelist, nested allocations and
 * all application resources until reboot. On COMPLETED the application reply
 * still requires protocol validation; SCM success is not biometric success.
 *
 * Return: Existing checked-call errors, -EINVAL for invalid ranges/metadata,
 * -EOPNOTSUPP for unsupported whitelists, or the feature-query transport error.
 */
int qcom_scm_qseecom_app_send_mod32_checked(u32 app_id,
		void *request, size_t request_size, void *response, size_t response_size,
		void *whitelist, const struct qcom_scm_qseecom_ref32 *refs,
		unsigned int num_refs, struct qcom_scm_qseecom_outcome *outcome)
{
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_TZ_APPS,
		.svc = QSEECOM_TZ_SVC_APP_ID_PLACEHOLDER,
		.cmd = 6, /* TZ_APP_QSAPP_SEND_DATA_WITH_WHITELIST_ID */
		.arginfo = QCOM_SCM_ARGS(7, QCOM_SCM_VAL,
			QCOM_SCM_RW, QCOM_SCM_VAL, QCOM_SCM_RW,
			QCOM_SCM_VAL, QCOM_SCM_RW, QCOM_SCM_VAL),
	};
	struct qcom_qseecom_range req, rsp, list, nested[QCOM_QSEECOM_MAX_REFS];
	unsigned int i, j;
	u32 version;
	int ret;

	if (!outcome)
		return -EINVAL;
	*outcome = (struct qcom_scm_qseecom_outcome){};
	if (!app_id || num_refs > QCOM_QSEECOM_MAX_REFS || (num_refs && !refs) ||
	    !qcom_qseecom_range(request, request_size, &req) ||
	    !qcom_qseecom_range(response, response_size, &rsp) ||
	    !qcom_qseecom_range(whitelist, QCOM_QSEECOM_WHITELIST_SIZE, &list))
		return -EINVAL;
	if ((qcom_qseecom_overlap(&req, &rsp) &&
	     (req.first != rsp.first || req.last != rsp.last)) ||
	    qcom_qseecom_overlap(&list, &req) || qcom_qseecom_overlap(&list, &rsp))
		return -EINVAL;
	for (i = 0; i < num_refs; i++) {
		if (request_size < sizeof(u32) || refs[i].offset > 0x3fffffff ||
		    refs[i].offset > request_size - sizeof(u32) ||
		    !qcom_qseecom_range(refs[i].buffer, refs[i].size, &nested[i]) ||
		    /* Stock rejects an exclusive endpoint at or above 4 GiB. */
		    nested[i].last >= U32_MAX ||
		    qcom_qseecom_overlap(&nested[i], &req) ||
		    qcom_qseecom_overlap(&nested[i], &rsp) ||
		    qcom_qseecom_overlap(&nested[i], &list))
			return -EINVAL;
		for (j = 0; j < i; j++) {
			if (qcom_qseecom_overlap(&nested[i], &nested[j]) ||
			    (refs[i].offset < refs[j].offset + sizeof(u32) &&
			     refs[j].offset < refs[i].offset + sizeof(u32)))
				return -EINVAL;
		}
	}

	mutex_lock(&qcom_scm_qseecom_call_lock);
	ret = qcom_scm_qseecom_whitelist_version_locked(&version);
	if (ret)
		goto unlock;
	if (version < 0x400000) { /* MAKE_WHITELIST_VERSION(1, 0, 0) */
		ret = -EOPNOTSUPP;
		goto unlock;
	}
	memset(whitelist, 0, QCOM_QSEECOM_WHITELIST_SIZE);
	for (i = 0; i < num_refs; i++) {
		put_unaligned_le32(nested[i].first, (u8 *)request + refs[i].offset);
		put_unaligned_le32(0x80000000U | refs[i].offset, (u8 *)whitelist + i * 8);
		put_unaligned_le32(refs[i].size, (u8 *)whitelist + i * 8 + 4);
	}
	desc.args[0] = app_id;
	desc.args[1] = req.first;
	desc.args[2] = request_size;
	desc.args[3] = rsp.first;
	desc.args[4] = response_size;
	desc.args[5] = list.first;
	desc.args[6] = QCOM_QSEECOM_WHITELIST_SIZE;
	ret = qcom_scm_qseecom_lifecycle_call_locked(&desc, false, true, outcome);
unlock:
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}
EXPORT_SYMBOL_GPL(qcom_scm_qseecom_app_send_mod32_checked);

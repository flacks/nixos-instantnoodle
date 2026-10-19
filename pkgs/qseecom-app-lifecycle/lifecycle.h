/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef __QCOM_QSEECOM_LIFECYCLE_H
#define __QCOM_QSEECOM_LIFECYCLE_H

#include <linux/types.h>

struct module;

enum qcom_scm_qseecom_completion {
	QCOM_QSEECOM_NOT_SUBMITTED,
	QCOM_QSEECOM_COMPLETED,
	QCOM_QSEECOM_UNRESOLVED,
};

/**
 * struct qcom_scm_qseecom_outcome - Ownership result of a lifecycle request
 * @completion: Whether request memory may be released.
 * @transport_status: SCM transport status, when submitted.
 * @listener_status: Callback dispatch error, independent of SCM transport.
 * @result: Raw QSEE result, when submitted.
 * @response_type: Raw QSEE response type, when submitted.
 * @data: Raw QSEE response data, when submitted.
 * @app_id: Valid loaded app ID on successful load, zero otherwise.
 *
 * NOT_SUBMITTED and COMPLETED permit releasing the request's staging memory.
 * UNRESOLVED requires retaining every allocation visible to secure world until
 * reboot. It also quarantines the QSEECOM interface against further calls.
 * A completed failed shutdown does not release ownership of the loaded app.
 */
struct qcom_scm_qseecom_outcome {
	enum qcom_scm_qseecom_completion completion;
	int transport_status;
	int listener_status;
	u64 result;
	u64 response_type;
	u64 data;
	u32 app_id;
};

/* Caller owns mdt_size + image_size bytes; extra staging bytes are zeroed. */
int qcom_scm_qseecom_app_load_checked(void *image, size_t mdt_size,
				    size_t image_size,
				    struct qcom_scm_qseecom_outcome *outcome);
int qcom_scm_qseecom_app_shutdown_checked(u32 app_id,
					struct qcom_scm_qseecom_outcome *outcome);

/**
 * struct qcom_scm_qseecom_listener - Caller-owned QSEE filesystem/service bridge
 * @id: Nonzero firmware service number.
 * @buffer: Initialized, page-aligned, contiguous TZ memory owned by the caller.
 * @size: Complete registered buffer length.
 * @service: Fill a reply, returning zero for success or an errno for failure.
 * @owner: Module containing the callback; NULL for built-in callbacks.
 *
 * Metadata, buffer and callback context must stay stable until successful
 * deregistration. Registration pins @owner, including on unresolved completion.
 * Failure to deregister never releases that pin or the caller's ownership.
 * @service runs with the global QSEECOM mutex held and must not enter QSEECOM
 * recursively. It must bound any wait for userspace (at most ten seconds).
 * It may sleep. A successful return means the entire reply is ready for TZ.
 * Registration does not grant the provider access to any host filesystem.
 */
struct qcom_scm_qseecom_listener {
	u32 id;
	void *buffer;
	size_t size;
	int (*service)(struct qcom_scm_qseecom_listener *listener);
	struct module *owner;
};

/* Up to sixteen disjoint listeners. On unresolved registration retain the
 * object, callback context, buffer and pool until reboot. On successful
 * registration retain them until unregister returns zero. A NOT_SUBMITTED
 * duplicate registration does not cancel an earlier registration.
 */
int qcom_scm_qseecom_listener_register_checked(
		struct qcom_scm_qseecom_listener *listener,
		struct qcom_scm_qseecom_outcome *outcome);
int qcom_scm_qseecom_listener_unregister_checked(
		struct qcom_scm_qseecom_listener *listener,
		struct qcom_scm_qseecom_outcome *outcome);

#define QCOM_QSEECOM_MAX_REFS 4
#define QCOM_QSEECOM_WHITELIST_SIZE (QCOM_QSEECOM_MAX_REFS * 8)

/**
 * struct qcom_scm_qseecom_ref32 - One contiguous nested command buffer
 * @buffer: Caller-owned, initialized TZ allocation.
 * @size: Complete shared extent, including app-specific padding.
 * @offset: Offset of the little-endian 32-bit pointer field in the request.
 *
 * Buffers must be disjoint from the request, response, whitelist and each
 * other. The entire physical range must fit the stock modified-32-bit ABI.
 * This descriptor is kernel metadata; it is never passed to secure world.
 */
struct qcom_scm_qseecom_ref32 {
	void *buffer;
	size_t size;
	u32 offset;
};

/* Read-only feature query, serialized with all other QSEECom calls. */
int qcom_scm_qseecom_whitelist_version(u32 *version);

/* Caller owns every supplied allocation until understood terminal completion.
 * whitelist must own QCOM_QSEECOM_WHITELIST_SIZE bytes of TZ memory.
 * Request and response may be identical or disjoint, not partially overlap.
 * On rejection before application submission, payload and whitelist stay
 * unchanged. A feature query may have occurred; no legacy fallback is made.
 */
int qcom_scm_qseecom_app_send_mod32_checked(u32 app_id,
		void *request, size_t request_size, void *response, size_t response_size,
		void *whitelist, const struct qcom_scm_qseecom_ref32 *refs,
		unsigned int num_refs, struct qcom_scm_qseecom_outcome *outcome);

#endif

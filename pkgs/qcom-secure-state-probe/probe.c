// SPDX-License-Identifier: GPL-2.0-only
/* Included in qcom_scm.c only by the manual OnePlus 8 diagnostic kernel.
 * Stock OnePlus SM8250 scm.c: SCM_SVC_INFO/TZ_INFO_GET_SECURE_STATE (4),
 * zero arguments, desc.ret[0]. XBL VerifiedBootDxe uses the same query.
 * No Keymaster, storage, fuse-writing or boot-state-setting commands.
 */
static DEFINE_MUTEX(secure_state_probe_lock);
static bool secure_state_probe_done;
static int secure_state_availability_ret;
static u64 secure_state_availability;
static int secure_state_query_ret = -ENODATA;
static u64 secure_state_word;

static int secure_state_probe_get(char *buffer, const struct kernel_param *kp)
{
	const struct qcom_scm_desc availability = {
		.svc = QCOM_SCM_SVC_INFO,
		.cmd = QCOM_SCM_INFO_IS_CALL_AVAIL,
		.owner = ARM_SMCCC_OWNER_SIP,
		.arginfo = QCOM_SCM_ARGS(1),
		.args[0] = SCM_SMC_FNID(QCOM_SCM_SVC_INFO, 4) |
			(ARM_SMCCC_OWNER_SIP << ARM_SMCCC_OWNER_SHIFT),
	};
	const struct qcom_scm_desc query = {
		.svc = QCOM_SCM_SVC_INFO,
		.cmd = 4,
		.owner = ARM_SMCCC_OWNER_SIP,
		.arginfo = QCOM_SCM_ARGS(0),
	};
	struct qcom_scm_res result = {};
	int length;

	if (!of_machine_is_compatible("oneplus,instantnoodle") ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;
	/* Acquire the SCM driver's published initialization state. */
	if (!qcom_scm_is_available())
		return -EAGAIN;
	if (qcom_scm_convention != SMC_CONVENTION_ARM_64)
		return -EOPNOTSUPP;

	mutex_lock(&secure_state_probe_lock);
	if (!secure_state_probe_done) {
		secure_state_probe_done = true;
		/* Keep availability failure separate from an unsupported command.
		 * qcom_scm_call retains the driver's normal SMC serialization.
		 */
		secure_state_availability_ret = qcom_scm_call(__scm->dev, &availability, &result);
		if (!secure_state_availability_ret)
			secure_state_availability = result.result[0];
		if (!secure_state_availability_ret && secure_state_availability == 1) {
			memset(&result, 0, sizeof(result));
			secure_state_query_ret = qcom_scm_call(__scm->dev, &query, &result);
			if (!secure_state_query_ret)
				secure_state_word = result.result[0];
		}
	}
	/* Do not turn a failed/skipped query into an apparently valid zero word.
	 * Preserve all returned bits; exact firmware predicates are host-side.
	 */
	if (secure_state_query_ret) {
		length = scnprintf(buffer, PAGE_SIZE,
			"availability_transport=%d availability_raw=0x%016llx query_transport=%d raw=unavailable\n",
			secure_state_availability_ret, secure_state_availability, secure_state_query_ret);
	} else {
		length = scnprintf(buffer, PAGE_SIZE,
			"availability_transport=%d availability_raw=0x%016llx query_transport=0 raw=0x%016llx\n",
			secure_state_availability_ret, secure_state_availability, secure_state_word);
	}
	mutex_unlock(&secure_state_probe_lock);
	return length;
}

static const struct kernel_param_ops secure_state_probe_ops = {
	.get = secure_state_probe_get,
};
module_param_cb(secure_state_probe, &secure_state_probe_ops, NULL, 0400);
MODULE_PARM_DESC(secure_state_probe, "Development only: cached read-only SCM hardware security-state query");

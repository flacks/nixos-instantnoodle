// SPDX-License-Identifier: GPL-2.0-only
/* Manually selected, bounded diagnostics; never accepts external key blobs. */
#include <linux/err.h>
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/slab.h>
#include <linux/unaligned.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_tzmem.h>

static bool get_version;
module_param(get_version, bool, 0400);
MODULE_PARM_DESC(get_version, "Send GET_VERSION (firmware may initialize secure storage)");

static unsigned int key_test;
module_param(key_test, uint, 0400);
MODULE_PARM_DESC(key_test, "0=off, 1=invalid blob, 2=disposable AES key, 3=unconfigured state, 4=RAM sharing parameters; modes 3/4 skip GET_VERSION");

static bool configure_zero;
module_param(configure_zero, bool, 0400);
MODULE_PARM_DESC(configure_zero, "After NOT_CONFIGURED, try zero Android version metadata for this test boot");

#define KM_BUFFER_SIZE 0xa000
#define KM_MAX_BLOB 8192
#define KM_INVALID_KEY_BLOB (-33)

/* Stock legacy_configure at ELF 0x14074 uses the same 12-byte parameter
 * records as generation. This bounded Linux test claims no Android version
 * or patch level. It never supplies root-of-trust data or upgrades a key.
 * AOSP configure is once per boot; check the NOT_CONFIGURED state first.
 */
static int keymaster_configure_zero(u32 app_id, u8 *buffer)
{
	static const u32 tags[] = { 0x300002c1, 0x300002c2, 0x300002ce };
	u32 req_size = 12 + ARRAY_SIZE(tags) * 12;
	u8 *response = buffer + req_size;
	unsigned int i;
	s32 status;
	int ret;

	memset(buffer, 0, KM_BUFFER_SIZE);
	put_unaligned_le32(0x116, buffer);
	put_unaligned_le32(12, buffer + 4);
	put_unaligned_le32(ARRAY_SIZE(tags), buffer + 8);
	for (i = 0; i < ARRAY_SIZE(tags); i++)
		put_unaligned_le32(tags[i], buffer + 12 + i * 12);
	memset(response, 0xff, 16);
	ret = qcom_scm_qseecom_app_send(app_id, buffer, req_size, response,
				      KM_BUFFER_SIZE - req_size);
	pr_info("keymaster_lookup: CONFIGURE_ZERO transport=%d\n", ret);
	if (ret)
		return ret;
	status = (s32)get_unaligned_le32(response);
	pr_info("keymaster_lookup: CONFIGURE_ZERO status=%d\n", status);
	return status ? -EIO : 0;
}

/* Stock legacy_get_key_characteristics at ELF 0x143c0: seven u32 fields,
 * followed by the key blob. Response starts immediately after the request.
 */
static int keymaster_check_blob(u32 app_id, u8 *buffer, const u8 *blob,
			       u32 blob_size, s32 expected, const char *label)
{
	u32 req_size = 28 + blob_size;
	u8 *response = buffer + req_size;
	s32 status;
	int ret;

	if (!blob_size || blob_size > KM_MAX_BLOB)
		return -EINVAL;
	memset(buffer, 0, KM_BUFFER_SIZE);
	put_unaligned_le32(0x109, buffer);
	put_unaligned_le32(28, buffer + 4);
	put_unaligned_le32(blob_size, buffer + 8);
	memcpy(buffer + 28, blob, blob_size);
	memset(response, 0xff, 16);
	ret = qcom_scm_qseecom_app_send(app_id, buffer, req_size, response,
				      KM_BUFFER_SIZE - req_size);
	pr_info("keymaster_lookup: %s transport=%d\n", label, ret);
	if (ret)
		return ret;
	status = (s32)get_unaligned_le32(response);
	pr_info("keymaster_lookup: %s status=%d expected=%d\n", label, status, expected);
	return status == expected ? 0 : -EPROTO;
}

/* Stock generate_key_common at ELF 0x13e20 and params_serialize at 0x1303c:
 * 12-byte request header, then 12-byte tag/value records. Constants are from
 * AOSP keymaster_defs.h. No auth, rollback resistance or storage-key requests;
 * explicitly require a standalone blob for this disposable test.
 */
static int keymaster_generate_test_key(u32 app_id, u8 *buffer, u8 *blob,
				       u32 *blob_size)
{
	static const u32 params[][2] = {
		{ 0x20000001, 0 },   /* PURPOSE: ENCRYPT */
		{ 0x20000001, 1 },   /* PURPOSE: DECRYPT */
		{ 0x10000002, 32 },  /* ALGORITHM: AES */
		{ 0x30000003, 256 }, /* KEY_SIZE */
		{ 0x20000004, 32 },  /* BLOCK_MODE: GCM */
		{ 0x20000006, 1 },   /* PADDING: NONE */
		{ 0x30000008, 128 }, /* MIN_MAC_LENGTH */
		{ 0x1000012d, 0 },   /* BLOB_USAGE_REQUIREMENTS: STANDALONE */
		{ 0x700001f7, 1 },   /* NO_AUTH_REQUIRED: disposable test only */
	};
	u32 req_size = 12 + ARRAY_SIZE(params) * 12;
	u32 response_size = KM_BUFFER_SIZE - req_size;
	u8 *response = buffer + req_size;
	u32 offset, size;
	s32 status;
	unsigned int i;
	int ret;

	memset(buffer, 0, KM_BUFFER_SIZE);
	put_unaligned_le32(0x108, buffer);
	put_unaligned_le32(12, buffer + 4);
	put_unaligned_le32(ARRAY_SIZE(params), buffer + 8);
	for (i = 0; i < ARRAY_SIZE(params); i++) {
		put_unaligned_le32(params[i][0], buffer + 12 + i * 12);
		put_unaligned_le32(params[i][1], buffer + 16 + i * 12);
	}
	memset(response, 0xff, 16);
	ret = qcom_scm_qseecom_app_send(app_id, buffer, req_size, response, response_size);
	pr_info("keymaster_lookup: GENERATE_TEST_KEY transport=%d\n", ret);
	if (ret)
		return ret;
	status = (s32)get_unaligned_le32(response);
	pr_info("keymaster_lookup: GENERATE_TEST_KEY status=%d\n", status);
	if (status)
		return -EIO;
	offset = get_unaligned_le32(response + 8);
	size = get_unaligned_le32(response + 12);
	if (offset < 16 || offset > response_size || size < 0x18b ||
	    size > KM_MAX_BLOB || size > response_size - offset)
		return -EPROTO;
	memcpy(blob, response + offset, size);
	*blob_size = size;
	pr_info("keymaster_lookup: disposable key blob_size=%u (contents withheld)\n", size);
	return 0;
}

/* Stock legacy GET_HMAC_SHARING_PARAMETERS (0x20e): four-byte request,
 * status + two 32-byte fields. TA 4.558 handler 0x6ad4 uses two PRNG reads
 * and a per-boot RAM cache; command-table configuration/storage flags are 0.
 * This checks that path, not entropy quality or authenticated key release.
 */
static int keymaster_sharing_params(u32 app_id, u8 *buffer)
{
	u8 saved[64] = {};
	u8 *response = buffer + 4;
	u8 any, all;
	s32 status;
	unsigned int attempt, field, i;
	int ret = 0;

	for (attempt = 0; attempt < 2; attempt++) {
		memset(buffer, 0, KM_BUFFER_SIZE);
		put_unaligned_le32(0x20e, buffer);
		memset(response, 0xff, 68);
		ret = qcom_scm_qseecom_app_send(app_id, buffer, 4, response,
					      KM_BUFFER_SIZE - 4);
		pr_info("keymaster_lookup: SHARING_PARAMS attempt=%u transport=%d\n",
			attempt + 1, ret);
		if (ret)
			break;
		status = (s32)get_unaligned_le32(response);
		pr_info("keymaster_lookup: SHARING_PARAMS attempt=%u status=%d\n",
			attempt + 1, status);
		if (status) {
			ret = -EIO;
			break;
		}
		/* Reject empty or untouched sentinel fields without logging values. */
		for (field = 0; field < 2; field++) {
			any = 0;
			all = 0xff;
			for (i = 0; i < 32; i++) {
				any |= response[4 + field * 32 + i];
				all &= response[4 + field * 32 + i];
			}
			if (!any || all == 0xff) {
				ret = -EPROTO;
				goto out;
			}
		}
		if (!attempt) {
			memcpy(saved, response + 4, sizeof(saved));
		} else {
			for (i = 0; i < sizeof(saved); i++) {
				if (saved[i] != response[4 + i]) {
					ret = -EPROTO;
					goto out;
				}
			}
			pr_info("keymaster_lookup: sharing parameters stable within boot; contents withheld\n");
		}
	}
out:
	memzero_explicit(saved, sizeof(saved));
	return ret;
}

static int keymaster_run_key_test(u32 app_id)
{
	const struct qcom_tzmem_pool_config config = {
		.initial_size = KM_BUFFER_SIZE,
		.policy = QCOM_TZMEM_POLICY_STATIC,
	};
	struct qcom_tzmem_pool *pool;
	u8 *buffer, *blob;
	u32 blob_size = 0;
	int ret;

	pool = qcom_tzmem_pool_new(&config);
	if (IS_ERR(pool))
		return PTR_ERR(pool);
	buffer = qcom_tzmem_alloc(pool, KM_BUFFER_SIZE, GFP_KERNEL);
	if (!buffer) {
		ret = -ENOMEM;
		goto free_pool;
	}
	blob = kzalloc(KM_MAX_BLOB, GFP_KERNEL);
	if (!blob) {
		ret = -ENOMEM;
		goto free_buffer;
	}
	/* A fixed, fabricated blob; never reads a real Android key or key directory. */
	if (key_test >= 3) {
		ret = keymaster_check_blob(app_id, buffer, blob, 400, -64,
					   "UNCONFIGURED_BLOB");
		if (!ret && key_test == 4) {
			ret = keymaster_sharing_params(app_id, buffer);
			if (!ret)
				ret = keymaster_check_blob(app_id, buffer, blob, 400, -64,
						   "STILL_UNCONFIGURED");
		}
		goto free_blob;
	}
	if (configure_zero) {
		ret = keymaster_check_blob(app_id, buffer, blob, 400, -64,
					   "UNCONFIGURED_BLOB");
		if (ret)
			goto free_blob;
		ret = keymaster_configure_zero(app_id, buffer);
		if (ret)
			goto free_blob;
	}
	ret = keymaster_check_blob(app_id, buffer, blob, 400, KM_INVALID_KEY_BLOB,
				   "INVALID_BLOB");
	if (ret || key_test == 1)
		goto free_blob;
	ret = keymaster_generate_test_key(app_id, buffer, blob, &blob_size);
	if (ret)
		goto free_blob;
	ret = keymaster_check_blob(app_id, buffer, blob, blob_size, 0, "VALID_BLOB");
	if (ret)
		goto free_blob;
	blob[blob_size - 1] ^= 1;
	ret = keymaster_check_blob(app_id, buffer, blob, blob_size, KM_INVALID_KEY_BLOB,
				   "TAMPERED_BLOB");
	blob[blob_size - 1] ^= 1;
	if (!ret)
		ret = keymaster_check_blob(app_id, buffer, blob, blob_size, 0, "RESTORED_BLOB");
free_blob:
	kfree_sensitive(blob);
free_buffer:
	memzero_explicit(buffer, KM_BUFFER_SIZE);
	qcom_tzmem_free(buffer);
free_pool:
	qcom_tzmem_pool_free(pool);
	pr_info("keymaster_lookup: key_test=%u result=%d; RAM buffers released\n", key_test, ret);
	return ret;
}

/* Verified in the stock libkeymasterdeviceutils constructor at ELF 0x2380.
 * Match its 0xa000-byte shared buffer: 4-byte request, response at offset 4.
 * Never call the constructor itself: it also loads apps and sets versions.
 * Firmware command table 0x37410 also routes GET_VERSION through storage
 * initialization, potentially adding secure-storage partitions. This is not
 * a guaranteed read-only operation. State-only mode deliberately skips it.
 */
static int keymaster_get_version(u32 app_id)
{
	const struct qcom_tzmem_pool_config config = {
		.initial_size = 0xa000,
		.policy = QCOM_TZMEM_POLICY_STATIC,
	};
	struct qcom_tzmem_pool *pool;
	__le32 *buffer, *response;
	u32 api_major, api_minor, ta_major, ta_minor;
	s32 status;
	int ret;

	pool = qcom_tzmem_pool_new(&config);
	if (IS_ERR(pool))
		return PTR_ERR(pool);
	buffer = qcom_tzmem_alloc(pool, 0xa000, GFP_KERNEL);
	if (!buffer) {
		ret = -ENOMEM;
		goto free_pool;
	}
	memset(buffer, 0, 0xa000);
	buffer[0] = cpu_to_le32(0x200);
	response = buffer + 1;
	/* An untouched response must not look like successful status zero. */
	memset(response, 0xff, 5 * sizeof(*response));
	ret = qcom_scm_qseecom_app_send(app_id, buffer, 4, response, 0x9ffc);
	pr_info("keymaster_lookup: GET_VERSION transport=%d\n", ret);
	if (ret)
		goto free_buffer;
	status = (s32)le32_to_cpu(response[0]);
	api_major = le32_to_cpu(response[1]);
	api_minor = le32_to_cpu(response[2]);
	ta_major = le32_to_cpu(response[3]);
	ta_minor = le32_to_cpu(response[4]);
	pr_info("keymaster_lookup: GET_VERSION status=%d api=%u.%u ta=%u.%u\n",
		status, api_major, api_minor, ta_major, ta_minor);
	if (status)
		ret = -EIO;
	else if (!api_major || !ta_major || api_major == U32_MAX ||
		 api_minor == U32_MAX || ta_major == U32_MAX || ta_minor == U32_MAX)
		ret = -EPROTO;
	else if (key_test && (api_major != 4 || api_minor != 0 ||
			     ta_major != 4 || ta_minor != 558))
		ret = -EOPNOTSUPP;
free_buffer:
	qcom_tzmem_free(buffer);
free_pool:
	qcom_tzmem_pool_free(pool);
	return ret;
}

static int __init keymaster_lookup_init(void)
{
	static const char * const names[] = {
		"nixos_lookup_absent", "keymaster64", "keymaster",
	};
	unsigned int i;
	u32 keymaster_id = 0;
	int ret;

	if (key_test > 4 || (configure_zero && (!key_test || key_test >= 3)) ||
	    (key_test >= 3 && get_version))
		return -EINVAL;

	if (!(of_machine_is_compatible("oneplus,instantnoodle") ||
	      of_machine_is_compatible("oneplus,instantnoodlet")) ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		u32 app_id = 0;
		int ret = qcom_scm_qseecom_app_get_id(names[i], &app_id);

		pr_info("keymaster_lookup: name=%s status=%d app_id=%u\n",
			names[i], ret, app_id);
		/* Require a valid negative control before looking up the real apps. */
		if (i == 0 && ret != -ENOENT)
			return ret ? ret : -EPROTO;
		if (ret && ret != -ENOENT)
			return ret;
		if (i && !ret && !keymaster_id)
			keymaster_id = app_id;
	}
	if (get_version || key_test) {
		if (!keymaster_id)
			return -ENOENT;
		/* The exact-firmware harness checks the image hash for state-only mode.
		 * Unlike the version request, 0x109 has no storage-initialization flag;
		 * its unconfigured result precedes the command handler entirely.
		 */
		if (key_test >= 3)
			return keymaster_run_key_test(keymaster_id);
		ret = keymaster_get_version(keymaster_id);
		if (!ret && key_test)
			ret = keymaster_run_key_test(keymaster_id);
		return ret;
	}
	pr_info("keymaster_lookup: complete; no application commands sent\n");
	return 0;
}

static void __exit keymaster_lookup_exit(void)
{
	pr_info("keymaster_lookup: unloaded\n");
}

module_init(keymaster_lookup_init);
module_exit(keymaster_lookup_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 bounded Keymaster lookup, version and disposable-key diagnostics");

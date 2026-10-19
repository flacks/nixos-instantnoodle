// SPDX-License-Identifier: GPL-2.0-only
/* Included by qcom_scm.c only in the opt-in OnePlus 8 development kernel.
 * Stock ABI: OnePlus cad09e061ef6, include/soc/qcom/qseecomi.h and
 * drivers/misc/qseecom.c; libdrmtime.so dispatch ELF 0x2138.
 * This is a bounded experiment, not a general QSEE listener driver.
 */
#include <linux/timekeeping.h>
#include <linux/unaligned.h>
#include <linux/random.h>
#include <linux/hex.h>
#include <crypto/sha2.h>

#define UTC_LISTENER 0xb
#define UTC_SERVICE 2
#define UTC_BUFFER_SIZE 0x5000
#define UTC_KM_SIZE 0xa000
#define UTC_MAX_CALLBACKS 8
#define UTC_MAX_BLOB 8192
#define UTC_FIXTURE_HEADER 108
#define UTC_FIXTURE_MAX_BLOB 1024
#define UTC_FIXTURE_MAX (UTC_FIXTURE_HEADER + UTC_FIXTURE_MAX_BLOB)

struct utc_probe {
	u8 *listener;
	u8 *km;
	u32 app_id;
	u8 *blob;
	u32 blob_size;
	u64 operation;
	u8 *fixture;
	u32 fixture_size;
	bool registered;
	bool smcinvoke;
	bool poisoned;
	unsigned int callbacks;
};

/* A failed transport/deregistration may retain secure-world references.
 * In that case preserve every allocation until reboot and refuse retries.
 */
static bool utc_probe_poisoned;

/* Disposable test fixture only: magic[8], version:u32, blob_size:u32,
 * nonce[12], ciphertext/tag[48], plaintext SHA256[32], opaque blob.
 * Neither a raw wrapping key nor plaintext is exported. One create/reuse
 * attempt per boot; a fresh boot is also required by the configure guard.
 */
static u8 utc_fixture[UTC_FIXTURE_MAX];
static u32 utc_fixture_size;
static bool utc_fixture_imported, utc_fixture_used;

static void utc_fixture_clear(void)
{
	memzero_explicit(utc_fixture, sizeof(utc_fixture));
	utc_fixture_size = 0;
	utc_fixture_imported = false;
}

static bool utc_fixture_valid(const u8 *data, u32 size)
{
	u32 blob_size;

	if (size < UTC_FIXTURE_HEADER || size > UTC_FIXTURE_MAX ||
	    memcmp(data, "KMGCMT01", 8) || get_unaligned_le32(data + 8) != 1)
		return false;
	blob_size = get_unaligned_le32(data + 12);
	return blob_size >= 0x18b && blob_size <= UTC_FIXTURE_MAX_BLOB &&
	       size - UTC_FIXTURE_HEADER == blob_size &&
	       get_unaligned_le64(data + UTC_FIXTURE_HEADER) == 0x4b4d4b44;
}

static int utc_fixture_set(const char *val, const struct kernel_param *kp)
{
	size_t length = strlen(val);
	u8 *data;
	int ret = 0;

	if (length && val[length - 1] == '\n')
		length--;
	mutex_lock(&qcom_scm_qseecom_call_lock);
	if (length == 5 && !memcmp(val, "clear", 5)) {
		utc_fixture_clear();
		goto out;
	}
	if (utc_probe_poisoned || utc_fixture_used || utc_fixture_size) {
		ret = -EBUSY;
		goto out;
	}
	if (!length || length % 2 || length > 2 * UTC_FIXTURE_MAX) {
		ret = -EINVAL;
		goto out;
	}
	data = kzalloc(length / 2, GFP_KERNEL);
	if (!data) {
		ret = -ENOMEM;
		goto out;
	}
	if (hex2bin(data, val, length / 2) || !utc_fixture_valid(data, length / 2)) {
		ret = -EINVAL;
	} else {
		memcpy(utc_fixture, data, length / 2);
		utc_fixture_size = length / 2;
		utc_fixture_imported = true;
	}
	kfree_sensitive(data);
out:
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}

static int utc_fixture_get(char *buffer, const struct kernel_param *kp)
{
	int ret = -ENODATA;

	mutex_lock(&qcom_scm_qseecom_call_lock);
	if (utc_fixture_size && !utc_fixture_imported && !utc_probe_poisoned) {
		bin2hex(buffer, utc_fixture, utc_fixture_size);
		ret = utc_fixture_size * 2;
		buffer[ret++] = '\n';
		buffer[ret] = '\0';
	}
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}

static int utc_listener_call(u32 command, u64 arg0, u64 arg1, u64 arg2,
			     struct qcom_scm_qseecom_resp *res)
{
	struct qcom_scm_desc desc = {
		.owner = ARM_SMCCC_OWNER_TRUSTED_OS,
		.svc = UTC_SERVICE,
		.cmd = command,
		.args = { arg0, arg1, arg2 },
	};
	int ret;

	if (command == 1 || command == 6)
		desc.arginfo = QCOM_SCM_ARGS(3, QCOM_SCM_VAL, QCOM_SCM_RW, QCOM_SCM_VAL);
	else if (command == 3)
		desc.arginfo = QCOM_SCM_ARGS(2, QCOM_SCM_VAL, QCOM_SCM_VAL);
	else
		desc.arginfo = QCOM_SCM_ARGS(1, QCOM_SCM_VAL);
	ret = __qcom_scm_qseecom_call(&desc, res);
	pr_info("qseecom_utc: listener_cmd=%u transport=%d result=%lld type=%llx data=%llx\n",
		command, ret, res->result, res->resp_type, res->data);
	return ret;
}

static bool utc_pending(const struct qcom_scm_qseecom_resp *res)
{
	return res->result == QSEECOM_RESULT_INCOMPLETE ||
	       res->result == QSEECOM_RESULT_BLOCKED_ON_LISTENER;
}

/* Hold the existing QSEECom mutex across the original call and every reply.
 * Coherent TZ allocations need ordering barriers, not streaming DMA syncs.
 * Unknown INCOMPLETE requests receive explicit failure, never fake success.
 */
static int utc_complete(struct utc_probe *p, struct qcom_scm_qseecom_resp *res)
{
	unsigned int n;
	int ret;

	for (n = 0; utc_pending(res) && n < UTC_MAX_CALLBACKS; n++) {
		u64 listener = res->data;
		u32 status = U32_MAX;

		if (res->result == QSEECOM_RESULT_BLOCKED_ON_LISTENER) {
			/* No other call owns our listener: continue this session once
			 * it is reported available, as in the stock reentrancy path.
			 */
			if (!p->registered || listener != UTC_LISTENER)
				goto poison;
			ret = utc_listener_call(p->smcinvoke ? 7 : 4,
				p->smcinvoke ? res->resp_type : p->app_id, 0, 0, res);
			if (ret == -EIO && p->smcinvoke)
				ret = utc_listener_call(4, p->app_id, 0, 0, res);
		} else {
			if (p->registered && listener == UTC_LISTENER) {
				struct timespec64 now;
				u32 command;

				dma_rmb();
				command = get_unaligned_le32(p->listener);
				pr_info("qseecom_utc: callback command=0x%x\n", command);
				if (command == 0x302) {
					ktime_get_real_ts64(&now);
					memset(p->listener, 0, 16);
					if (now.tv_sec >= 1577836800 && now.tv_sec <= U32_MAX) {
						put_unaligned_le32(now.tv_sec, p->listener + 4);
						/* Stock 0x302 reports whole seconds. */
					} else {
						put_unaligned_le32(U32_MAX, p->listener + 12);
					}
					status = 0;
					p->callbacks++;
				}
				dma_wmb();
			}
			ret = utc_listener_call(3, listener, status, 0, res);
		}
		if (ret)
			goto poison;
	}
	if (utc_pending(res))
		goto poison;
	return res->result == QSEECOM_RESULT_SUCCESS ? 0 : -EIO;
poison:
	p->poisoned = true;
	return -EUCLEAN;
}

static int utc_register(struct utc_probe *p)
{
	struct qcom_scm_qseecom_resp res = {};
	int ret;

	memset(p->listener, 0, UTC_BUFFER_SIZE);
	dma_wmb();
	p->smcinvoke = true;
	ret = utc_listener_call(6, UTC_LISTENER, qcom_tzmem_to_phys(p->listener),
				UTC_BUFFER_SIZE, &res);
	if (ret == -EIO) {
		p->smcinvoke = false;
		ret = utc_listener_call(1, UTC_LISTENER, qcom_tzmem_to_phys(p->listener),
					UTC_BUFFER_SIZE, &res);
	}
	if (ret || utc_pending(&res)) {
		p->poisoned = true;
		return -EUCLEAN;
	}
	if (res.result != QSEECOM_RESULT_SUCCESS)
		return -EIO;
	p->registered = true;
	return 0;
}

static int utc_unregister(struct utc_probe *p)
{
	struct qcom_scm_qseecom_resp res = {};
	int ret = utc_listener_call(2, UTC_LISTENER, 0, 0, &res);

	if (ret || res.result != QSEECOM_RESULT_SUCCESS) {
		p->poisoned = true;
		return -EUCLEAN;
	}
	p->registered = false;
	pr_info("qseecom_utc: deregistered\n");
	return 0;
}

static int utc_km_send(struct utc_probe *p, u32 size, const char *label, s32 *status)
{
	struct qcom_scm_qseecom_resp res = {};
	struct qcom_scm_desc desc = {
		.owner = QSEECOM_TZ_OWNER_TZ_APPS,
		.svc = QSEECOM_TZ_SVC_APP_ID_PLACEHOLDER,
		.cmd = QSEECOM_TZ_CMD_APP_SEND,
		.arginfo = QCOM_SCM_ARGS(5, QCOM_SCM_VAL, QCOM_SCM_RW,
					QCOM_SCM_VAL, QCOM_SCM_RW, QCOM_SCM_VAL),
		.args = { p->app_id, qcom_tzmem_to_phys(p->km), size,
			  qcom_tzmem_to_phys(p->km + size), UTC_KM_SIZE - size },
	};
	int ret;

	memset(p->km + size, 0xff, 16);
	/* Stock legacy_finish_operation supplies this writable output window. */
	if (get_unaligned_le32(p->km) == 0x112) {
		put_unaligned_le32(16, p->km + size + 8);
		put_unaligned_le32(UTC_KM_SIZE - size - 16, p->km + size + 12);
	}
	dma_wmb();
	ret = __qcom_scm_qseecom_call(&desc, &res);
	pr_info("qseecom_utc: %s transport=%d outer=%lld type=%llx data=%llx\n",
		label, ret, res.result, res.resp_type, res.data);
	if (ret) {
		p->poisoned = true;
		return ret;
	}
	ret = utc_complete(p, &res);
	if (ret)
		return ret;
	dma_rmb();
	*status = (s32)get_unaligned_le32(p->km + size);
	pr_info("qseecom_utc: %s status=%d\n", label, *status);
	return 0;
}

static int utc_km_blob(struct utc_probe *p, s32 expected)
{
	s32 status;
	int ret;

	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x109, p->km);
	put_unaligned_le32(28, p->km + 4);
	put_unaligned_le32(400, p->km + 8);
	ret = utc_km_send(p, 428, "FABRICATED_BLOB", &status);
	return ret ? ret : status == expected ? 0 : -EPROTO;
}

static int utc_km_configure(struct utc_probe *p)
{
	static const u32 tags[] = { 0x300002c1, 0x300002c2, 0x300002ce };
	s32 status;
	unsigned int i;
	int ret;

	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x116, p->km);
	put_unaligned_le32(12, p->km + 4);
	put_unaligned_le32(ARRAY_SIZE(tags), p->km + 8);
	for (i = 0; i < ARRAY_SIZE(tags); i++)
		put_unaligned_le32(tags[i], p->km + 12 + 12 * i);
	ret = utc_km_send(p, 48, "CONFIGURE_ZERO", &status);
	return ret ? ret : status ? -EPROTO : 0;
}

static int utc_km_generate(struct utc_probe *p, const char *label, s32 *status)
{
	static const u32 params[][2] = {
		{ 0x20000001, 0 }, { 0x20000001, 1 }, /* encrypt/decrypt */
		{ 0x10000002, 32 }, { 0x30000003, 256 }, /* AES-256 */
		{ 0x20000004, 32 }, { 0x20000006, 1 }, /* GCM/no padding */
		{ 0x30000008, 128 }, { 0x1000012d, 0 }, /* tag/standalone */
		{ 0x700001f7, 1 }, /* NO_AUTH_REQUIRED: disposable mechanics */
	};
	unsigned int i;

	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x108, p->km);
	put_unaligned_le32(12, p->km + 4);
	put_unaligned_le32(ARRAY_SIZE(params), p->km + 8);
	for (i = 0; i < ARRAY_SIZE(params); i++) {
		put_unaligned_le32(params[i][0], p->km + 12 + 12 * i);
		put_unaligned_le32(params[i][1], p->km + 16 + 12 * i);
	}
	/* No response payload is exposed. Any returned blob is wiped on cleanup. */
	return utc_km_send(p, 120, label, status);
}

/* Check offsets by subtraction so firmware-controlled additions cannot wrap. */
static bool utc_window(u32 capacity, u32 header, u32 offset, u32 size, u32 limit)
{
	return offset >= header && offset <= capacity && size &&
	       size <= limit && size <= capacity - offset;
}

static int utc_save_blob(struct utc_probe *p)
{
	u8 *response = p->km + 120;
	u32 offset = get_unaligned_le32(response + 8);
	u32 size = get_unaligned_le32(response + 12);
	const u8 *b;

	if (!utc_window(UTC_KM_SIZE - 120, 16, offset, size, UTC_MAX_BLOB) || size < 0x18b)
		return -EPROTO;
	b = response + offset;
	/* Stock getCharacteristicsLegacy/parseTeeParams: packed public header.
	 * Authenticate the opaque blob via 0x109 before trusting these fields.
	 */
	if (get_unaligned_le64(b) != 0x4b4d4b44)
		return -EPROTO;
	memcpy(p->blob, b, size);
	p->blob_size = size;
	pr_info("qseecom_utc: blob_size=%u contents withheld\n", size);
	return 0;
}

static int utc_check_saved_blob(struct utc_probe *p, s32 expected, const char *label)
{
	s32 status;
	int ret;

	if (!p->blob_size || p->blob_size > UTC_MAX_BLOB)
		return -EINVAL;
	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x109, p->km);
	put_unaligned_le32(28, p->km + 4);
	put_unaligned_le32(p->blob_size, p->km + 8);
	memcpy(p->km + 28, p->blob, p->blob_size);
	ret = utc_km_send(p, 28 + p->blob_size, label, &status);
	return ret ? ret : status == expected ? 0 : -EPROTO;
}

static int utc_blob_characteristics(struct utc_probe *p)
{
	const u8 *b = p->blob;
	int ret = utc_check_saved_blob(p, 0, "VALID_BLOB");

	if (ret)
		return ret;
	/* Public authorization list starts at 0x1c; offsets from stock parser.
	 * Require exactly the requested AES-256, GCM, encrypt/decrypt, 128-bit
	 * minimum tag and NO_AUTH_REQUIRED disposable policy, not a TPM claim.
	 */
	if (!b[0x34] || get_unaligned_le32(b + 0x35) != 32 ||
	    !b[0x39] || get_unaligned_le32(b + 0x3a) != 256 ||
	    get_unaligned_le32(b + 0x30) != 2 ||
	    get_unaligned_le32(b + 0x1c) != 0 || get_unaligned_le32(b + 0x20) != 1 ||
	    get_unaligned_le32(b + 0x52) != 1 || get_unaligned_le32(b + 0x3e) != 32 ||
	    !b[0x9f] || get_unaligned_le32(b + 0xa0) != 128 || !b[0xef])
		return -EPROTO;
	pr_info("qseecom_utc: authenticated blob characteristics match AES256/GCM disposable policy\n");
	p->blob[p->blob_size - 1] ^= 1;
	ret = utc_check_saved_blob(p, -33, "TAMPERED_BLOB");
	p->blob[p->blob_size - 1] ^= 1;
	if (ret)
		return ret;
	return utc_check_saved_blob(p, 0, "RESTORED_BLOB");
}

/* Stock legacy_begin_operation: 24-byte header, blob, 12-byte tag records,
 * optional nonce bytes. Begin response: handle@8, nonce@20, nonce length@36.
 * Encrypt requests a fresh TEE nonce; decrypt supplies that same nonce.
 */
static int utc_begin(struct utc_probe *p, bool decrypt, u8 nonce[12])
{
	u32 params, size, count = decrypt ? 4 : 3;
	u8 *r;
	static const u32 tags[][2] = {
		{ 0x20000004, 32 }, { 0x20000006, 1 }, { 0x300003eb, 128 },
	};
	s32 status;
	unsigned int i;
	int ret;

	if (p->operation || !p->blob_size || p->blob_size > UTC_MAX_BLOB)
		return -EINVAL;
	params = 24 + p->blob_size;
	size = params + count * 12 + (decrypt ? 12 : 0);
	r = p->km + size;
	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x10f, p->km);
	put_unaligned_le32(decrypt ? 1 : 0, p->km + 4);
	put_unaligned_le32(24, p->km + 8);
	put_unaligned_le32(p->blob_size, p->km + 12);
	put_unaligned_le32(params, p->km + 16);
	put_unaligned_le32(count, p->km + 20);
	memcpy(p->km + 24, p->blob, p->blob_size);
	for (i = 0; i < ARRAY_SIZE(tags); i++) {
		put_unaligned_le32(tags[i][0], p->km + params + i * 12);
		put_unaligned_le32(tags[i][1], p->km + params + i * 12 + 4);
	}
	if (decrypt) {
		put_unaligned_le32(0x900003e9, p->km + params + 36);
		/* Byte offsets are relative to this parameter table, not the request. */
		put_unaligned_le32(48, p->km + params + 40);
		put_unaligned_le32(12, p->km + params + 44);
		memcpy(p->km + params + 48, nonce, 12);
	}
	ret = utc_km_send(p, size, decrypt ? "BEGIN_DECRYPT" : "BEGIN_ENCRYPT", &status);
	if (ret || status)
		return ret ? ret : -EPROTO;
	p->operation = get_unaligned_le64(r + 8);
	if (!p->operation || p->operation == U64_MAX) {
		/* Successful begin with unusable handle cannot be safely aborted. */
		p->poisoned = true;
		return -EUCLEAN;
	}
	if (!decrypt) {
		if (get_unaligned_le32(r + 36) != 12)
			return -EPROTO;
		memcpy(nonce, r + 20, 12);
	}
	return 0;
}

static int utc_abort(struct utc_probe *p, s32 expected)
{
	s32 status;
	int ret;

	if (!p->operation)
		return 0;
	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x113, p->km);
	put_unaligned_le64(p->operation, p->km + 4);
	ret = utc_km_send(p, 12, "ABORT_OR_CLOSED", &status);
	if (ret || (status != 0 && status != -28)) {
		p->poisoned = true;
		return -EUCLEAN;
	}
	p->operation = 0;
	return status == expected ? 0 : -EPROTO;
}

/* Finish takes the entire short input, avoiding partial-output exposure before
 * GCM authentication. The 36-byte request leaves signature/extra params empty.
 * Inspect/copy output only after the expected status AND bounded length pass.
 */
static int utc_finish(struct utc_probe *p, const u8 *input, u32 length,
		      u8 *output, u32 output_length, s32 expected, const char *label)
{
	u32 size, offset, written;
	u8 *r;
	s32 status;
	int ret, closed;

	if (!p->operation || length > 48 || output_length > 48)
		return -EINVAL;
	size = 36 + length;
	r = p->km + size;
	memset(p->km, 0, UTC_KM_SIZE);
	put_unaligned_le32(0x112, p->km);
	put_unaligned_le64(p->operation, p->km + 4);
	put_unaligned_le32(36, p->km + 20);
	put_unaligned_le32(length, p->km + 24);
	memcpy(p->km + 36, input, length);
	ret = utc_km_send(p, size, label, &status);
	if (ret)
		return ret;
	ret = status == expected ? 0 : -EPROTO;
	if (!ret && !status) {
		offset = get_unaligned_le32(r + 8);
		written = get_unaligned_le32(r + 12);
		if (!utc_window(UTC_KM_SIZE - size, 16, offset, written, 48) ||
		    written != output_length)
			ret = -EPROTO;
		else
			memcpy(output, r + offset, written);
	}
	/* A completed finish must consume its handle, including failed GCM tags.
	 * If it did not, this abort also releases it before reporting failure.
	 */
	closed = utc_abort(p, -28);
	return ret ? ret : closed;
}

static int utc_roundtrip(struct utc_probe *p)
{
	u8 plaintext[32], ciphertext[48] = {}, recovered[32] = {}, nonce[12] = {};
	int ret;

	get_random_bytes(plaintext, sizeof(plaintext));
	ret = utc_begin(p, false, nonce);
	if (ret)
		goto out;
	ret = utc_finish(p, plaintext, 32, ciphertext, 48, 0, "ENCRYPT");
	if (ret)
		goto out;
	ret = utc_begin(p, true, nonce);
	if (ret)
		goto out;
	ret = utc_finish(p, ciphertext, 48, recovered, 32, 0, "DECRYPT");
	if (ret || memcmp(plaintext, recovered, 32)) {
		ret = ret ? ret : -EBADMSG;
		goto out;
	}
	pr_info("qseecom_utc: AES-GCM round trip matched 32 private RAM bytes\n");
	memzero_explicit(recovered, sizeof(recovered));
	ciphertext[47] ^= 1;
	ret = utc_begin(p, true, nonce);
	if (ret)
		goto out;
	ret = utc_finish(p, ciphertext, 48, recovered, 0, -30, "BAD_TAG");
	if (!ret)
		pr_info("qseecom_utc: bad GCM tag rejected; no plaintext copied\n");
	if (!ret && p->fixture) {
		if (p->blob_size > UTC_FIXTURE_MAX_BLOB) {
			ret = -E2BIG;
			goto out;
		}
		/* Restore the tag before keeping the authenticated encrypted test. */
		ciphertext[47] ^= 1;
		memcpy(p->fixture, "KMGCMT01", 8);
		put_unaligned_le32(1, p->fixture + 8);
		put_unaligned_le32(p->blob_size, p->fixture + 12);
		memcpy(p->fixture + 16, nonce, 12);
		memcpy(p->fixture + 28, ciphertext, 48);
		sha256(plaintext, sizeof(plaintext), p->fixture + 76);
		memcpy(p->fixture + UTC_FIXTURE_HEADER, p->blob, p->blob_size);
		p->fixture_size = UTC_FIXTURE_HEADER + p->blob_size;
	}
out:
	memzero_explicit(plaintext, sizeof(plaintext));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	memzero_explicit(recovered, sizeof(recovered));
	memzero_explicit(nonce, sizeof(nonce));
	return ret;
}

static int utc_reuse(struct utc_probe *p)
{
	u8 nonce[12], ciphertext[48], plaintext[32] = {}, digest[32] = {};
	int ret;

	if (!utc_fixture_valid(p->fixture, p->fixture_size) || p->registered)
		return -EINVAL;
	p->blob_size = get_unaligned_le32(p->fixture + 12);
	memcpy(p->blob, p->fixture + UTC_FIXTURE_HEADER, p->blob_size);
	memcpy(nonce, p->fixture + 16, sizeof(nonce));
	memcpy(ciphertext, p->fixture + 28, sizeof(ciphertext));
	ret = utc_blob_characteristics(p);
	if (ret)
		goto out;
	ret = utc_begin(p, true, nonce);
	if (ret)
		goto out;
	ret = utc_finish(p, ciphertext, 48, plaintext, 32, 0, "REUSE_DECRYPT");
	if (ret)
		goto out;
	sha256(plaintext, sizeof(plaintext), digest);
	if (memcmp(digest, p->fixture + 76, sizeof(digest))) {
		ret = -EBADMSG;
		goto out;
	}
	pr_info("qseecom_utc: retained fixture recovered 32 bytes; SHA256 matched\n");
	memzero_explicit(plaintext, sizeof(plaintext));
	ciphertext[47] ^= 1;
	ret = utc_begin(p, true, nonce);
	if (ret)
		goto out;
	ret = utc_finish(p, ciphertext, 48, plaintext, 0, -30, "REUSE_BAD_TAG");
	if (!ret)
		pr_info("qseecom_utc: reuse without UTC listener passed; bad tag rejected; callbacks=%u\n",
			p->callbacks);
out:
	memzero_explicit(plaintext, sizeof(plaintext));
	memzero_explicit(digest, sizeof(digest));
	memzero_explicit(nonce, sizeof(nonce));
	memzero_explicit(ciphertext, sizeof(ciphertext));
	return ret;
}

static int utc_probe_set(const char *val, const struct kernel_param *kp)
{
	struct utc_probe p = {};
	unsigned int mode;
	s32 before, during, after;
	int ret, cleanup;

	ret = kstrtouint(val, 0, &mode);
	if (ret || mode < 1 || mode > 5)
		return -EINVAL;
	if (!__scm || !__scm->mempool ||
	    !(of_machine_is_compatible("oneplus,instantnoodle") ||
	      of_machine_is_compatible("oneplus,instantnoodlet")) ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;
	if (mode >= 2) {
		ret = qcom_scm_qseecom_app_get_id("keymaster64", &p.app_id);
		if (ret)
			return ret;
	}
	mutex_lock(&qcom_scm_qseecom_call_lock);
	if (utc_probe_poisoned) {
		ret = -EUCLEAN;
		goto unlock;
	}
	if (mode >= 4) {
		if (utc_fixture_used || (mode == 4 && utc_fixture_size) ||
		    (mode == 5 && (!utc_fixture_size || !utc_fixture_imported))) {
			ret = -EBUSY;
			goto unlock;
		}
		utc_fixture_used = true;
	}
	p.listener = qcom_tzmem_alloc(__scm->mempool, UTC_BUFFER_SIZE, GFP_KERNEL);
	p.km = qcom_tzmem_alloc(__scm->mempool, UTC_KM_SIZE, GFP_KERNEL);
	if (!p.listener || !p.km) {
		ret = -ENOMEM;
		goto out;
	}
	if (mode >= 3) {
		p.blob = kzalloc(UTC_MAX_BLOB, GFP_KERNEL);
		if (!p.blob) {
			ret = -ENOMEM;
			goto out;
		}
	}
	if (mode >= 4) {
		p.fixture = kzalloc(UTC_FIXTURE_MAX, GFP_KERNEL);
		if (!p.fixture) {
			ret = -ENOMEM;
			goto out;
		}
		if (mode == 5) {
			memcpy(p.fixture, utc_fixture, utc_fixture_size);
			p.fixture_size = utc_fixture_size;
			utc_fixture_clear();
		}
	}
	pr_info("qseecom_utc: begin mode=%u\n", mode);
	if (mode >= 2) {
		/* Exact TA 4.558 must be hash-checked by the host harness. These
		 * commands have storage gate 0. Never send GET_VERSION/SET_VERSION.
		 */
		ret = utc_km_blob(&p, -64);
		if (ret)
			goto out;
		ret = utc_km_configure(&p);
		if (ret)
			goto out;
		ret = utc_km_blob(&p, -33);
		if (ret)
			goto out;
		if (mode == 5) {
			ret = utc_reuse(&p);
			goto out;
		}
		ret = utc_km_generate(&p, "BEFORE", &before);
		if (ret || before != -49) {
			ret = ret ? ret : -EPROTO;
			goto out;
		}
	}
	ret = utc_register(&p);
	if (ret)
		goto out;
	if (mode >= 2) {
		ret = utc_km_generate(&p, "DURING", &during);
		if (ret)
			goto out;
	}
	if (mode >= 3) {
		if (during) {
			ret = -EPROTO;
			goto out;
		}
		ret = utc_save_blob(&p);
		if (ret)
			goto out;
		ret = utc_blob_characteristics(&p);
		if (ret)
			goto out;
		ret = utc_roundtrip(&p);
		if (ret)
			goto out;
	}
	ret = utc_unregister(&p);
	if (ret)
		goto out;
	if (mode >= 2) {
		ret = utc_km_generate(&p, "AFTER", &after);
		if (ret)
			goto out;
		pr_info("qseecom_utc: comparison before=%d during=%d after=%d callbacks=%u\n",
			before, during, after, p.callbacks);
		if (after != -49)
			ret = -EPROTO;
	}
out:
	if (p.operation && !p.poisoned) {
		cleanup = utc_abort(&p, 0);
		if (cleanup)
			ret = cleanup;
	}
	if (p.registered && !p.poisoned) {
		cleanup = utc_unregister(&p);
		if (cleanup)
			ret = cleanup;
	}
	if (p.poisoned) {
		utc_probe_poisoned = true;
		pr_err("qseecom_utc: uncertain ownership; buffers retained, REBOOT REQUIRED\n");
	} else {
		if (p.km) {
			memzero_explicit(p.km, UTC_KM_SIZE);
			qcom_tzmem_free(p.km);
		}
		if (p.listener) {
			memzero_explicit(p.listener, UTC_BUFFER_SIZE);
			qcom_tzmem_free(p.listener);
		}
		if (mode == 4 && !ret && utc_fixture_valid(p.fixture, p.fixture_size)) {
			memcpy(utc_fixture, p.fixture, p.fixture_size);
			utc_fixture_size = p.fixture_size;
			pr_info("qseecom_utc: disposable encrypted fixture ready; raw keys withheld\n");
		}
		pr_info("qseecom_utc: complete mode=%u result=%d buffers_released=1\n", mode, ret);
	}
	/* The private copy was never shared by address with the secure world. */
	kfree_sensitive(p.blob);
	kfree_sensitive(p.fixture);
	if (mode >= 4 && (ret || p.poisoned))
		utc_fixture_clear();
unlock:
	mutex_unlock(&qcom_scm_qseecom_call_lock);
	return ret;
}

static const struct kernel_param_ops utc_probe_ops = { .set = utc_probe_set };
module_param_cb(qseecom_utc_probe, &utc_probe_ops, NULL, 0200);
MODULE_PARM_DESC(qseecom_utc_probe, "Development only: 1=UTC lifecycle, 2=Keymaster comparison, 3=GCM validation, 4=create fixture, 5=reuse fixture");
static const struct kernel_param_ops utc_fixture_ops = {
	.set = utc_fixture_set, .get = utc_fixture_get,
};
module_param_cb(qseecom_utc_fixture, &utc_fixture_ops, NULL, 0600);
MODULE_PARM_DESC(qseecom_utc_fixture, "Development only: bounded encrypted disposable fixture; use probe mode 4=create, 5=reuse");

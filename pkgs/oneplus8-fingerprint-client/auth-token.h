/* SPDX-License-Identifier: GPL-2.0-only */
/* Legacy Keymaster requests for an ephemeral, fingerprint-bound HMAC key. */
#pragma once
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#define KM_AUTH_PAGE 4096
#define KM_AUTH_BYTES (2 * KM_AUTH_PAGE)
#define KM_AUTH_BLOB_MAX 2048
#define KM_AUTH_TOKEN_BYTES 69

struct km_auth {
	uint8_t *buffer;
	uint8_t blob[KM_AUTH_BLOB_MAX];
	uint32_t blob_size;
	uint64_t operation;
	bool poisoned;
	int (*send)(struct km_auth *auth, uint32_t request_size);
};

static uint32_t km_auth_get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t km_auth_get64(const uint8_t *p)
{
	return km_auth_get32(p) | (uint64_t)km_auth_get32(p + 4) << 32;
}

static void km_auth_put32(uint8_t *p, uint32_t value)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = value >> (8 * i);
}

static void km_auth_put64(uint8_t *p, uint64_t value)
{
	km_auth_put32(p, value);
	km_auth_put32(p + 4, value >> 32);
}

static void km_auth_parameter(uint8_t *p, uint32_t tag, uint64_t value)
{
	km_auth_put32(p, tag);
	km_auth_put64(p + 4, value);
}

static int km_auth_call(struct km_auth *auth, uint32_t size)
{
	int ret;
	uint32_t status;

	if (auth->poisoned || !auth->buffer || !auth->send || !size || size > KM_AUTH_PAGE)
		return -EINVAL;
	memset(auth->buffer + KM_AUTH_PAGE, 0xff, KM_AUTH_PAGE);
	ret = auth->send(auth, size);
	status = km_auth_get32(auth->buffer + KM_AUTH_PAGE);
	if (ret || status == UINT32_MAX) {
		auth->poisoned = true;
		return ret ? ret : -EPROTO;
	}
	/* All supported legacy Keymaster results are success or negative errors. */
	return (int32_t)status > 0 ? -EPROTO : (int32_t)status;
}

static bool km_auth_window(uint32_t offset, uint32_t size, uint32_t maximum)
{
	return offset >= 16 && offset <= KM_AUTH_PAGE && size && size <= maximum &&
	       size <= KM_AUTH_PAGE - offset;
}

static int km_auth_generate_once(struct km_auth *auth, uint64_t secure_user_id)
{
	static const uint32_t tags[] = {
	    0x20000001, 0x10000002, 0x30000003, 0x20000005, 0x30000008, 0xa00001f6, 0x100001f8,
	};
	const uint64_t values[] = {2, 128, 256, 4, 256, secure_user_id, 2};
	uint8_t *p = auth->buffer, *r;
	uint32_t offset, size;
	int ret;

	if (!p || auth->poisoned || auth->operation || auth->blob_size || !secure_user_id ||
	    secure_user_id == UINT64_MAX)
		return -EINVAL;
	/* HMAC-SHA256 signing, fingerprint authentication for every operation.
	 * Neither NO_AUTH_REQUIRED nor AUTH_TIMEOUT is permitted in this policy.
	 */
	memset(p, 0, KM_AUTH_BYTES);
	km_auth_put32(p, 0x108);
	km_auth_put32(p + 4, 12);
	km_auth_put32(p + 8, 7);
	for (unsigned i = 0; i < 7; i++)
		km_auth_parameter(p + 12 + i * 12, tags[i], values[i]);
	ret = km_auth_call(auth, 96);
	if (ret)
		return ret;
	r = p + KM_AUTH_PAGE;
	offset = km_auth_get32(r + 8);
	size = km_auth_get32(r + 12);
	if (!km_auth_window(offset, size, sizeof(auth->blob)) || size < 8 ||
	    km_auth_get64(r + offset) != UINT64_C(0x4b4d4b44))
		return -EPROTO;
	memcpy(auth->blob, r + offset, size);
	auth->blob_size = size;
	return 0;
}

static int km_auth_generate(struct km_auth *auth, uint64_t secure_user_id)
{
	static const uint32_t tags[] = {0x300002c1, 0x300002c2, 0x300002ce};
	int ret = km_auth_generate_once(auth, secure_user_id);

	/* Password-only boots do not run the encrypted-root Keymaster provider.
	 * Match its Linux configuration (OS/vendor versions and patch levels zero),
	 * without touching an already configured TA or weakening the HMAC policy.
	 * Retry once only for KM_ERROR_KEYMASTER_NOT_CONFIGURED.
	 */
	if (ret != -64 || auth->poisoned)
		return ret;
	memset(auth->buffer, 0, KM_AUTH_BYTES);
	km_auth_put32(auth->buffer, 0x116);
	km_auth_put32(auth->buffer + 4, 12);
	km_auth_put32(auth->buffer + 8, 3);
	for (unsigned i = 0; i < 3; i++)
		km_auth_parameter(auth->buffer + 12 + i * 12, tags[i], 0);
	ret = km_auth_call(auth, 48);
	return ret ? ret : km_auth_generate_once(auth, secure_user_id);
}

static int km_auth_begin(struct km_auth *auth)
{
	uint8_t *p = auth->buffer;
	uint32_t parameters;
	int ret;

	if (!p || auth->poisoned || auth->operation || !auth->blob_size ||
	    auth->blob_size > sizeof(auth->blob))
		return -EINVAL;
	parameters = 24 + auth->blob_size;
	memset(p, 0, KM_AUTH_BYTES);
	km_auth_put32(p, 0x10f);
	km_auth_put32(p + 4, 2); /* SIGN */
	km_auth_put32(p + 8, 24);
	km_auth_put32(p + 12, auth->blob_size);
	km_auth_put32(p + 16, parameters);
	km_auth_put32(p + 20, 2);
	memcpy(p + 24, auth->blob, auth->blob_size);
	km_auth_parameter(p + parameters, 0x20000005, 4);	 /* SHA-256 */
	km_auth_parameter(p + parameters + 12, 0x300003eb, 256); /* MAC_LENGTH */
	ret = km_auth_call(auth, parameters + 24);
	if (ret)
		return ret;
	auth->operation = km_auth_get64(p + KM_AUTH_PAGE + 8);
	if (!auth->operation || auth->operation == UINT64_MAX) {
		auth->poisoned = true; /* Cannot safely abort an unknown operation. */
		return -EPROTO;
	}
	return 0;
}

static int km_auth_finish(struct km_auth *auth, const uint8_t token[KM_AUTH_TOKEN_BYTES])
{
	uint8_t *p = auth->buffer, *r;
	int ret;

	if (!p || !token || auth->poisoned || !auth->operation || auth->operation == UINT64_MAX)
		return -EINVAL;
	/* Sign the empty message. The output is only an operation-completion
	 * check; it is never a replacement for the fingerprint HAT's own MAC.
	 * Legacy AUTH_TOKEN is a 69-byte blob, relative to the parameter array.
	 */
	memset(p, 0, KM_AUTH_BYTES);
	km_auth_put32(p, 0x112);
	km_auth_put64(p + 4, auth->operation);
	km_auth_put32(p + 12, 36);
	km_auth_put32(p + 16, 1);
	km_auth_put32(p + 36, 0x900003ea);
	km_auth_put32(p + 40, 12);
	km_auth_put32(p + 44, KM_AUTH_TOKEN_BYTES);
	memcpy(p + 48, token, KM_AUTH_TOKEN_BYTES);
	ret = km_auth_call(auth, 117);
	if (ret)
		return ret;
	r = p + KM_AUTH_PAGE;
	if (!km_auth_window(km_auth_get32(r + 8), km_auth_get32(r + 12), 32) ||
	    km_auth_get32(r + 12) != 32)
		return -EPROTO;
	return 0;
}

static int km_auth_abort(struct km_auth *auth, bool finished)
{
	uint8_t *p = auth->buffer;
	int ret;

	if (!p || auth->poisoned || !auth->operation || auth->operation == UINT64_MAX)
		return -EINVAL;
	memset(p, 0, KM_AUTH_BYTES);
	km_auth_put32(p, 0x113);
	km_auth_put64(p + 4, auth->operation);
	ret = km_auth_call(auth, 12);
	if (ret && ret != -28) {
		auth->poisoned = true;
		return ret;
	}
	auth->operation = 0;
	/* Finish destroys the operation even on authentication rejection. */
	return finished && ret != -28 ? -EPROTO : 0;
}

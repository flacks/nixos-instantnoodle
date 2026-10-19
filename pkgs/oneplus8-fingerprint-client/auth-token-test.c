/* SPDX-License-Identifier: GPL-2.0-only */
/* Packet/lifecycle tests only. The mock is not cryptographic verification. */
#include "auth-token.h"
#include <assert.h>
#include <stdio.h>

static unsigned calls, fault;
static bool configured = true;
static unsigned configurations;
static const uint64_t sid = UINT64_C(0x1234567890abcdef);
static const uint64_t operation = UINT64_C(0x1122334455667788);

static uint32_t get32(const uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint64_t get64(const uint8_t *p) { return get32(p) | (uint64_t)get32(p + 4) << 32; }

static void put32(uint8_t *p, uint32_t v)
{
	for (unsigned i = 0; i < 4; i++)
		p[i] = v >> (8 * i);
}

static void put64(uint8_t *p, uint64_t v)
{
	put32(p, v);
	put32(p + 4, v >> 32);
}

static int send_request(struct km_auth *auth, uint32_t size)
{
	uint8_t *p = auth->buffer, *r = p + KM_AUTH_PAGE;
	uint32_t command = get32(p);

	calls++;
	assert(size <= KM_AUTH_PAGE && get32(r) == UINT32_MAX);
	if (fault == 1)
		return -EIO;
	if (fault == 2)
		return 0; /* Unwritten status must not become success. */
	put32(r, 0);
	if (command == 0x108) {
		const uint32_t tags[] = {
		    0x20000001, 0x10000002, 0x30000003, 0x20000005,
		    0x30000008, 0xa00001f6, 0x100001f8,
		};
		const uint64_t values[] = {2, 128, 256, 4, 256, sid, 2};

		assert(size == 96 && get32(p + 4) == 12 && get32(p + 8) == 7);
		for (unsigned i = 0; i < 7; i++) {
			assert(get32(p + 12 + i * 12) == tags[i]);
			assert(get64(p + 16 + i * 12) == values[i]);
		}
		if (!configured || fault == 15) {
			put32(r, (uint32_t)-64);
			return 0;
		}
		if (fault == 16) {
			put32(r, (uint32_t)-49);
			return 0;
		}
		put32(r + 8, fault == 3 ? KM_AUTH_PAGE - 4 : 16);
		put32(r + 12, fault == 4 ? KM_AUTH_BLOB_MAX + 1 : 512);
		put64(r + 16, fault == 5 ? 0 : UINT64_C(0x4b4d4b44));
	} else if (command == 0x116) {
		const uint32_t tags[] = {0x300002c1, 0x300002c2, 0x300002ce};

		configurations++;
		assert(size == 48 && get32(p + 4) == 12 && get32(p + 8) == 3);
		for (unsigned i = 0; i < 3; i++) {
			assert(get32(p + 12 + i * 12) == tags[i]);
			assert(get64(p + 16 + i * 12) == 0);
		}
		if (fault == 17)
			return -EIO;
		put32(r, fault == 14 ? (uint32_t)-38 : fault == 18 ? UINT32_MAX : 0);
		configured = fault != 14 && fault != 18;
	} else if (command == 0x10f) {
		assert(size == 24 + 512 + 24 && get32(p + 4) == 2);
		assert(get32(p + 8) == 24 && get32(p + 12) == 512);
		assert(get32(p + 16) == 536 && get32(p + 20) == 2);
		assert(get64(p + 24) == UINT64_C(0x4b4d4b44));
		assert(get32(p + 536) == 0x20000005 && get64(p + 540) == 4);
		assert(get32(p + 548) == 0x300003eb && get64(p + 552) == 256);
		put64(r + 8, fault == 6 ? 0 : fault == 7 ? UINT64_MAX : operation);
	} else if (command == 0x112) {
		assert(size == 117 && get64(p + 4) == operation);
		assert(get32(p + 12) == 36 && get32(p + 16) == 1);
		for (unsigned i = 20; i < 36; i++)
			assert(!p[i]);
		assert(get32(p + 36) == 0x900003ea);
		assert(get32(p + 40) == 12 && get32(p + 44) == KM_AUTH_TOKEN_BYTES);
		for (unsigned i = 0; i < KM_AUTH_TOKEN_BYTES; i++)
			assert(p[48 + i] == 0x93);
		put32(r, fault == 8 ? (uint32_t)-26 : 0);
		put32(r + 8, fault == 9 ? KM_AUTH_PAGE - 16 : 16);
		put32(r + 12, fault == 10 ? 31 : 32);
		memset(r + 16, 0x65, 32);
	} else {
		assert(command == 0x113 && size == 12 && get64(p + 4) == operation);
		put32(r, fault == 11 ? 0 : fault == 12 ? (uint32_t)-9 : (uint32_t)-28);
	}
	return 0;
}

int main(void)
{
	uint8_t buffer[KM_AUTH_BYTES], token[KM_AUTH_TOKEN_BYTES];
	struct km_auth auth = {.buffer = buffer, .send = send_request};

	memset(token, 0x93, sizeof(token));
	assert(km_auth_generate(&auth, 0) == -EINVAL && !calls);
	assert(km_auth_generate(&auth, UINT64_MAX) == -EINVAL && !calls);
	assert(!km_auth_generate(&auth, sid) && calls == 1 && auth.blob_size == 512);
	assert(!km_auth_begin(&auth) && calls == 2 && auth.operation == operation);
	assert(!km_auth_finish(&auth, token) && calls == 3);
	assert(!km_auth_abort(&auth, true) && calls == 4 && !auth.operation);
	for (fault = 1; fault <= 12; fault++) {
		auth = (struct km_auth){.buffer = buffer, .send = send_request};
		unsigned saved = fault;
		fault = 0;
		if (saved <= 5) {
			fault = saved;
			assert(km_auth_generate(&auth, sid) < 0 && !auth.blob_size);
			assert(auth.poisoned == (saved <= 2));
			continue;
		}
		assert(!km_auth_generate(&auth, sid));
		if (saved <= 7) {
			fault = saved;
			assert(km_auth_begin(&auth) < 0 && auth.poisoned);
			continue;
		}
		assert(!km_auth_begin(&auth));
		fault = saved;
		if (saved <= 10) {
			assert(km_auth_finish(&auth, token) == (saved == 8 ? -26 : -EPROTO));
			assert(!km_auth_abort(&auth, true) && !auth.operation);
		} else {
			assert(km_auth_abort(&auth, true) < 0);
			assert(auth.poisoned == (saved == 12));
		}
	}
	/* A password-only boot leaves Keymaster unconfigured. Configure once only
	 * for that explicit result, and preserve authentication and error handling.
	 */
	for (fault = 13; fault <= 18; fault++) {
		auth = (struct km_auth){.buffer = buffer, .send = send_request};
		calls = configurations = 0;
		configured = fault == 16;
		int ret = km_auth_generate(&auth, sid);

		if (fault == 13) {
			assert(!ret && calls == 3 && configurations == 1 && auth.blob_size == 512);
			auth = (struct km_auth){.buffer = buffer, .send = send_request};
			assert(!km_auth_generate(&auth, sid) && calls == 4 && configurations == 1);
		} else {
			int expected = fault == 14   ? -38
				       : fault == 15 ? -64
				       : fault == 16 ? -49
				       : fault == 17 ? -EIO
						     : -EPROTO;
			assert(ret == expected && !auth.blob_size && !auth.operation);
			assert(calls == (fault == 16 ? 1 : fault == 15 ? 3 : 2));
			assert(configurations == (fault == 16 ? 0 : 1));
			assert(auth.poisoned == (fault >= 17));
		}
	}
	puts("Auth-bound Keymaster packet and failure checks passed; hardware proof pending");
	return 0;
}

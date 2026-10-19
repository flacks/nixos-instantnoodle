/* Host control-flow/ABI fault injection, not a mock proof of TEE crypto. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <openssl/sha.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
#define U64_MAX UINT64_MAX
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
static u32 get_unaligned_le32(const void *p) { u32 v; memcpy(&v, p, 4); return v; }
static u64 get_unaligned_le64(const void *p) { u64 v; memcpy(&v, p, 8); return v; }
static void put_unaligned_le32(u32 v, void *p) { memcpy(p, &v, 4); }
static void put_unaligned_le64(u64 v, void *p) { memcpy(p, &v, 8); }
static void memzero_explicit(void *p, size_t n) { memset(p, 0, n); }
static void sha256(const u8 *p, size_t n, u8 out[32]) { SHA256(p, n, out); }
#include "protocol.h"

static u8 buffer[QKM_BUFFER_SIZE], envelope[QKM_HEADER_SIZE + 455], key[32];
static unsigned int calls, tests;
static int fail_at, configure_status, characteristics_status, begin_status, finish_status, abort_status;
static u32 response_offset, response_size;
static u64 handle;
static bool configured;

static int send_mock(struct qkm_request *p, u32 size)
{
	u32 cmd = get_unaligned_le32(p->buffer);
	u8 *r = p->buffer + size;
	if ((int)calls++ == fail_at)
		return -EIO;
	if (cmd == 0x112) {
		assert(get_unaligned_le32(r + 8) == 16);
		assert(get_unaligned_le32(r + 12) == QKM_BUFFER_SIZE - size - 16);
	}
	memset(r, 0, QKM_BUFFER_SIZE - size);
	switch (cmd) {
	case 0x109:
		assert(size == 28 + 455);
		assert(get_unaligned_le32(p->buffer + 4) == 28);
		assert(get_unaligned_le32(p->buffer + 8) == 455);
		assert(!memcmp(p->buffer + 28, envelope + QKM_HEADER_SIZE, 455));
		put_unaligned_le32(configured ? characteristics_status : -64, r);
		break;
	case 0x116:
		assert(!configured && size == 48);
		assert(get_unaligned_le32(p->buffer + 4) == 12);
		assert(get_unaligned_le32(p->buffer + 8) == 3);
		assert(get_unaligned_le32(p->buffer + 12) == 0x300002c1);
		assert(get_unaligned_le32(p->buffer + 24) == 0x300002c2);
		assert(get_unaligned_le32(p->buffer + 36) == 0x300002ce);
		for (unsigned int i = 0; i < 3; i++)
			assert(!get_unaligned_le64(p->buffer + 16 + i * 12));
		put_unaligned_le32(configure_status, r);
		configured = !configure_status;
		break;
	case 0x10f: {
		u32 params = 24 + 455;
		assert(size == params + 60 && configured);
		assert(get_unaligned_le32(p->buffer + 4) == 1);
		assert(get_unaligned_le32(p->buffer + 8) == 24);
		assert(get_unaligned_le32(p->buffer + 12) == 455);
		assert(get_unaligned_le32(p->buffer + 16) == params);
		assert(get_unaligned_le32(p->buffer + 20) == 4);
		assert(!memcmp(p->buffer + 24, envelope + QKM_HEADER_SIZE, 455));
		assert(get_unaligned_le32(p->buffer + params + 36) == 0x900003e9);
		assert(get_unaligned_le32(p->buffer + params + 40) == 48);
		assert(get_unaligned_le32(p->buffer + params + 44) == 12);
		assert(!memcmp(p->buffer + params + 48, envelope + 16, 12));
		put_unaligned_le32(begin_status, r);
		put_unaligned_le64(handle, r + 8);
		break;
	}
	case 0x112:
		assert(size == 84 && p->operation == handle);
		assert(get_unaligned_le64(p->buffer + 4) == handle);
		assert(get_unaligned_le32(p->buffer + 20) == 36);
		assert(get_unaligned_le32(p->buffer + 24) == 48);
		assert(!memcmp(p->buffer + 36, envelope + 28, 48));
		put_unaligned_le32(finish_status, r);
		put_unaligned_le32(response_offset, r + 8);
		put_unaligned_le32(response_size, r + 12);
		if (response_offset >= 16 && response_offset <= QKM_BUFFER_SIZE - size - 32)
			memcpy(r + response_offset, key, 32);
		break;
	case 0x113:
		assert(size == 12 && get_unaligned_le64(p->buffer + 4) == handle);
		put_unaligned_le32(abort_status, r);
		break;
	default:
		assert(!"unexpected secure-world command");
	}
	return 0;
}

static struct qkm_request reset(void)
{
	u8 *b = envelope + QKM_HEADER_SIZE;
	memset(buffer, 0, sizeof(buffer));
	memset(envelope, 0, sizeof(envelope));
	memset(key, 0x37, sizeof(key));
	memcpy(envelope, "KMGCMT01", 8);
	put_unaligned_le32(1, envelope + 8);
	put_unaligned_le32(455, envelope + 12);
	memset(envelope + 16, 0x12, 12);
	memset(envelope + 28, 0x48, 48);
	sha256(key, 32, envelope + 76);
	put_unaligned_le64(0x4b4d4b44, b);
	put_unaligned_le32(0, b + 0x1c); put_unaligned_le32(1, b + 0x20);
	put_unaligned_le32(2, b + 0x30);
	b[0x34] = 1; put_unaligned_le32(32, b + 0x35);
	b[0x39] = 1; put_unaligned_le32(256, b + 0x3a);
	put_unaligned_le32(32, b + 0x3e); put_unaligned_le32(1, b + 0x52);
	b[0x9f] = 1; put_unaligned_le32(128, b + 0xa0); b[0xef] = 1;
	calls = 0; fail_at = -1; configured = false;
	configure_status = characteristics_status = begin_status = finish_status = 0;
	abort_status = -28; response_offset = 16; response_size = 32; handle = 0x123456789;
	return (struct qkm_request){ .buffer = buffer, .send = send_mock };
}

static void check(struct qkm_request *p, bool success, bool poison)
{
	u8 output[32];
	memset(output, 0xaa, sizeof(output));
	int ret = qkm_unwrap(p, envelope, sizeof(envelope), output);
	assert((ret == 0) == success);
	assert(p->poisoned == poison);
	if (success)
		assert(!memcmp(output, key, 32));
	else
		for (unsigned int i = 0; i < sizeof(output); i++) assert(!output[i]);
	if (!poison) assert(!p->operation);
	tests++;
}

int main(void)
{
	struct qkm_request p = reset(); check(&p, true, false); assert(calls == 6);
	check(&p, true, false); assert(calls == 10); /* repeat release without reconfigure */
	p = reset(); configured = true; check(&p, true, false); assert(calls == 4);
	p = reset(); envelope[0] ^= 1; check(&p, false, false); assert(!calls);
	p = reset(); put_unaligned_le32(UINT32_MAX, envelope + 12); check(&p, false, false); assert(!calls);
	p = reset(); envelope[QKM_HEADER_SIZE] ^= 1; check(&p, false, false); assert(!calls);
	p = reset(); configure_status = -1; check(&p, false, false); assert(calls == 2);
	p = reset(); characteristics_status = -33; check(&p, false, false); assert(calls == 3);
	p = reset(); envelope[QKM_HEADER_SIZE + 0xef] = 0; check(&p, false, false); assert(calls == 3);
	p = reset(); begin_status = -38; check(&p, false, false); assert(calls == 4);
	p = reset(); finish_status = -30; check(&p, false, false); assert(calls == 6);
	p = reset(); envelope[76] ^= 1; check(&p, false, false); assert(calls == 6);
	p = reset(); abort_status = 0; check(&p, false, false); assert(calls == 6);
	p = reset(); abort_status = -55; check(&p, false, true); assert(calls == 6);
	p = reset(); handle = 0; check(&p, false, true); assert(calls == 4);
	p = reset(); handle = U64_MAX; check(&p, false, true); assert(calls == 4);
	for (int i = 0; i < 6; i++) {
		p = reset(); fail_at = i; check(&p, false, true); assert(calls == (unsigned)i + 1);
		unsigned int previous = calls;
		check(&p, false, true); assert(calls == previous);
	}
	u32 offsets[] = { 0, 15, QKM_BUFFER_SIZE - 84 - 31, QKM_BUFFER_SIZE, UINT32_MAX };
	for (unsigned int i = 0; i < ARRAY_SIZE(offsets); i++) {
		p = reset(); response_offset = offsets[i]; check(&p, false, false);
	}
	u32 sizes[] = { 0, 31, 33, UINT32_MAX };
	for (unsigned int i = 0; i < ARRAY_SIZE(sizes); i++) {
		p = reset(); response_size = sizes[i]; check(&p, false, false);
	}
	printf("{\"passed\":true,\"checks\":%u,\"hardware_crypto\":false,\"sanitizer\":\"undefined\"}\n", tests);
	return 0;
}

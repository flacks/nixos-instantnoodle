/* Host-only transport fault injection; probe.c is inserted below verbatim
 * except its two Linux includes. This file is never part of the kernel.
 */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef int32_t s32;
#define U32_MAX UINT32_MAX
#define U64_MAX UINT64_MAX
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define GFP_KERNEL 0
#define ARM_SMCCC_OWNER_TRUSTED_OS 50
#define QSEECOM_TZ_OWNER_TZ_APPS 48
#define QSEECOM_TZ_SVC_APP_ID_PLACEHOLDER 0
#define QSEECOM_TZ_CMD_APP_SEND 1
#define QSEECOM_RESULT_SUCCESS 0
#define QSEECOM_RESULT_INCOMPLETE 1
#define QSEECOM_RESULT_BLOCKED_ON_LISTENER 2
#define QCOM_SCM_VAL 0
#define QCOM_SCM_RW 2
#define QCOM_SCM_ARGS(n, ...) (n)
#define pr_info(...) ((void)0)
#define pr_err(...) ((void)0)
#define dma_rmb() ((void)0)
#define dma_wmb() ((void)0)
#define module_param_cb(...)
#define MODULE_PARM_DESC(...)
struct timespec64 { int64_t tv_sec, tv_nsec; };
struct kernel_param {};
struct kernel_param_ops {
	int (*set)(const char *, const struct kernel_param *);
	int (*get)(char *, const struct kernel_param *);
};
struct qcom_scm_desc { u32 owner, svc, cmd, arginfo; u64 args[5]; };
struct qcom_scm_qseecom_resp { int64_t result; u64 resp_type, data; };
static struct { void *mempool; } scm = { (void *)1 }, *__scm = &scm;
static int qcom_scm_qseecom_call_lock;
static bool locked, compatible = true;
static unsigned int frees;
static void *allocated[8];
static unsigned int allocations;
static void mutex_lock(int *lock) { assert(!locked); locked = true; }
static void mutex_unlock(int *lock) { assert(locked); locked = false; }
static int kstrtouint(const char *s, int base, unsigned int *v)
{
	char *end;
	*v = strtoul(s, &end, base);
	return *end ? -EINVAL : 0;
}
static bool of_machine_is_compatible(const char *s) { return compatible; }
static void *qcom_tzmem_alloc(void *pool, size_t size, int flags)
{
	void *p = calloc(1, size);
	assert(allocations < ARRAY_SIZE(allocated));
	allocated[allocations++] = p;
	return p;
}
static void qcom_tzmem_free(void *p) { frees++; free(p); }
static void memzero_explicit(void *p, size_t n) { memset(p, 0, n); }
static void *kzalloc(size_t n, int flags) { return calloc(1, n); }
static void kfree_sensitive(void *p) { free(p); }
static void get_random_bytes(void *p, size_t n) { memset(p, 0x37, n); }
/* Deterministic stand-in for host control-flow tests, not a crypto test.
 * The native probe uses the kernel's SHA256 implementation.
 */
static void sha256(const u8 *p, size_t n, u8 out[32])
{
	memset(out, 0, 32);
	for (size_t i = 0; i < n; i++) out[i % 32] ^= p[i];
}
static int hex2bin(u8 *out, const char *in, size_t n)
{
	for (size_t i = 0; i < n; i++) {
		int a = in[2*i], b = in[2*i+1];
		a = a >= '0' && a <= '9' ? a-'0' : a >= 'a' && a <= 'f' ? a-'a'+10 : -1;
		b = b >= '0' && b <= '9' ? b-'0' : b >= 'a' && b <= 'f' ? b-'a'+10 : -1;
		if (a < 0 || b < 0) return -EINVAL;
		out[i] = 16*a+b;
	}
	return 0;
}
static void bin2hex(char *out, const u8 *in, size_t n)
{
	const char *hex = "0123456789abcdef";
	for (size_t i = 0; i < n; i++) {
		out[2*i] = hex[in[i] >> 4]; out[2*i+1] = hex[in[i] & 15];
	}
}
static u64 qcom_tzmem_to_phys(void *p) { return (uintptr_t)p; }
static u32 get_unaligned_le32(const void *p) { u32 v; memcpy(&v, p, 4); return v; }
static void put_unaligned_le32(u32 v, void *p) { memcpy(p, &v, 4); }
static u64 get_unaligned_le64(const void *p) { u64 v; memcpy(&v, p, 8); return v; }
static void put_unaligned_le64(u64 v, void *p) { memcpy(p, &v, 8); }
static void ktime_get_real_ts64(struct timespec64 *t) { t->tv_sec = 1788912000; t->tv_nsec = 123; }
static int qcom_scm_qseecom_app_get_id(const char *n, u32 *id) { *id = 1; return 0; }
struct step { u32 cmd; int ret; int64_t result; u64 type, data; int64_t a0, a1; };
static struct step steps[32];
static unsigned int step_count, step_pos;
static int (*app_response)(const struct qcom_scm_desc *, struct qcom_scm_qseecom_resp *);
static int __qcom_scm_qseecom_call(const struct qcom_scm_desc *d,
				 struct qcom_scm_qseecom_resp *r)
{
	struct step *s;
	if (d->owner == 48) {
		assert(locked && app_response);
		return app_response(d, r);
	}
	assert(locked && step_pos < step_count);
	s = &steps[step_pos++];
	assert(d->owner == 50 && d->svc == 2 && d->cmd == s->cmd);
	if (s->a0 >= 0) assert(d->args[0] == (u64)s->a0);
	if (s->a1 >= 0) assert(d->args[1] == (u64)s->a1);
	*r = (struct qcom_scm_qseecom_resp){s->result, s->type, s->data};
	return s->ret;
}
/* PROBE_SOURCE */
static void plan(struct step *s, size_t n)
{
	memcpy(steps, s, n * sizeof(*s)); step_count = n; step_pos = 0;
}
#define PLAN(...) do { struct step s[] = { __VA_ARGS__ }; plan(s, ARRAY_SIZE(s)); } while (0)
static void done(void) { assert(step_pos == step_count); }
static void reset(void) { allocations = frees = 0; utc_probe_poisoned = false; }

static int finish_status, abort_status;
static u32 reply_offset, reply_length;
static unsigned int app_calls;
static int begin_response(const struct qcom_scm_desc *d, struct qcom_scm_qseecom_resp *r)
{
	u8 *request = (void *)(uintptr_t)d->args[1], *reply = (void *)(uintptr_t)d->args[3];
	u32 start = get_unaligned_le32(request + 16), count = get_unaligned_le32(request + 20);
	u32 capacity, offset, length;
	assert(get_unaligned_le32(request) == 0x10f && get_unaligned_le32(request + 4) == 1);
	assert(start < d->args[2] && count == 4);
	capacity = d->args[2] - start;
	assert(count <= capacity / 12);
	assert(get_unaligned_le32(request + start + 36) == 0x900003e9);
	offset = get_unaligned_le32(request + start + 40);
	length = get_unaligned_le32(request + start + 44);
	*r = (struct qcom_scm_qseecom_resp){0,0xee01,1};
	/* Trustlet 0xf7d0/0x10724/0xe82c: byte parameters use a nested
	 * buffer rooted at the parameter table, with its own bounds.
	 */
	if (offset < count * 12 || offset > capacity || length > capacity - offset) {
		put_unaligned_le32(-21, reply);
		return 0;
	}
	assert(length == 12);
	for (unsigned int i = 0; i < length; i++) assert(request[start + offset + i] == 0x5a);
	put_unaligned_le32(0, reply);
	put_unaligned_le64(123, reply + 8);
	return 0;
}
static int finish_response(const struct qcom_scm_desc *d, struct qcom_scm_qseecom_resp *r)
{
	u8 *request = (void *)(uintptr_t)d->args[1], *reply = (void *)(uintptr_t)d->args[3];
	u32 command = get_unaligned_le32(request);
	assert(d->svc == 0 && d->cmd == 1 && d->args[0] == 1);
	*r = (struct qcom_scm_qseecom_resp){0,0xee01,1};
	if (command == 0x112) {
		assert(get_unaligned_le64(request + 4) == 123);
		assert(d->args[2] == 84 && get_unaligned_le32(request + 20) == 36);
		assert(get_unaligned_le32(reply + 8) == 16);
		assert(get_unaligned_le32(reply + 12) == d->args[4] - 16);
		put_unaligned_le32(finish_status, reply);
		put_unaligned_le32(reply_offset, reply + 8);
		put_unaligned_le32(reply_length, reply + 12);
		/* Even failed replies may contain data: none may escape on error. */
		memset(reply + 16, 0x5a, 48);
	} else {
		assert(command == 0x113 && d->args[2] == 12);
		assert(get_unaligned_le64(request + 4) == 123);
		put_unaligned_le32(abort_status, reply);
	}
	app_calls++;
	return 0;
}
static bool reuse_configured;
static unsigned int reuse_finishes;
static int reuse_response(const struct qcom_scm_desc *d, struct qcom_scm_qseecom_resp *r)
{
	u8 *q = (void *)(uintptr_t)d->args[1], *reply = (void *)(uintptr_t)d->args[3];
	u32 command = get_unaligned_le32(q);
	*r = (struct qcom_scm_qseecom_resp){0,0xee01,1};
	app_calls++;
	switch (command) {
	case 0x109:
		if (get_unaligned_le32(q + 8) == 400)
			put_unaligned_le32(reuse_configured ? -33 : -64, reply);
		else {
			assert(get_unaligned_le32(q + 8) == 455);
			put_unaligned_le32(q[28+454] ? -33 : 0, reply);
		}
		return 0;
	case 0x116:
		assert(!reuse_configured);
		reuse_configured = true; put_unaligned_le32(0, reply); return 0;
	case 0x10f:
		return begin_response(d, r);
	case 0x112:
		finish_status = reuse_finishes++ ? -30 : 0;
		return finish_response(d, r);
	case 0x113:
		return finish_response(d, r);
	default:
		assert(!"Reuse must not generate keys or set boot state");
		return -EINVAL;
	}
}
int main(void)
{
	u8 buffer[UTC_BUFFER_SIZE] = {};
	struct utc_probe p = { .listener = buffer, .app_id = 1, .registered = true, .smcinvoke = true };
	struct qcom_scm_qseecom_resp r;

	/* Exact lifecycle may be repeated only after successful deregistration. */
	reset(); PLAN({6,0,0,0,0,11,-1}, {2,0,0,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == 0); done(); assert(frees == 2);
	PLAN({6,0,0,0,0,11,-1}, {2,0,0,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == 0); done(); assert(frees == 4);
	puts("PASS lifecycle and repeat after deregistration");

	reset(); PLAN({6,-EIO,0,0,0,11,-1}, {1,0,0,0,0,11,-1}, {2,0,0,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == 0); done(); assert(frees == 2);
	puts("PASS stock legacy registration fallback");

	reset(); PLAN({6,0,U32_MAX,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == -EIO); done(); assert(frees == 2);
	puts("PASS rejected registration never deregisters somebody else's listener");

	reset(); PLAN({6,0,0,0,0,11,-1}, {2,0,U32_MAX,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == -EUCLEAN); done(); assert(frees == 0);
	assert(utc_probe_poisoned && utc_probe_set("1", NULL) == -EUCLEAN); done();
	for (unsigned int i = 0; i < allocations; i++) free(allocated[i]);
	puts("PASS failed deregistration retains buffers and blocks retries");

	reset(); PLAN({6,-EBUSY,0,0,0,11,-1});
	assert(utc_probe_set("1", NULL) == -EUCLEAN); done(); assert(frees == 0);
	for (unsigned int i = 0; i < allocations; i++) free(allocated[i]);
	puts("PASS uncertain registration retains buffers");

	locked = true; put_unaligned_le32(0x302, buffer);
	r = (struct qcom_scm_qseecom_resp){1,0,11};
	PLAN({3,0,0,0,0,11,0}); assert(utc_complete(&p, &r) == 0); done();
	assert(p.callbacks == 1 && get_unaligned_le32(buffer) == 0);
	assert(get_unaligned_le32(buffer + 4) == 1788912000);
	assert(get_unaligned_le32(buffer + 8) == 0 && get_unaligned_le32(buffer + 12) == 0);
	puts("PASS UTC callback ABI and success completion");

	put_unaligned_le32(0x305, buffer); r = (struct qcom_scm_qseecom_resp){1,0,11};
	PLAN({3,0,0,0,0,11,U32_MAX}); assert(utc_complete(&p, &r) == 0); done();
	r = (struct qcom_scm_qseecom_resp){1,0,0x2000};
	PLAN({3,0,0,0,0,0x2000,U32_MAX}); assert(utc_complete(&p, &r) == 0); done();
	puts("PASS unknown command and listener get failure completion");

	put_unaligned_le32(0x302, buffer); r = (struct qcom_scm_qseecom_resp){2,1234,11};
	PLAN({7,0,1,0,11,1234,-1}, {3,0,0,0,0,11,0});
	assert(utc_complete(&p, &r) == 0); done();
	puts("PASS blocked session resumes before replying");

	p.poisoned = false; r = (struct qcom_scm_qseecom_resp){1,0,11};
	step_count = UTC_MAX_CALLBACKS; step_pos = 0;
	for (unsigned int i = 0; i < step_count; i++)
		steps[i] = (struct step){3,0,1,0,11,11,-1};
	assert(utc_complete(&p, &r) == -EUCLEAN); done(); assert(p.poisoned);
	puts("PASS callback loop bounded with retained ownership");

	locked = false; compatible = false; PLAN();
	assert(utc_probe_set("1", NULL) == -ENODEV); done();
	assert(utc_probe_set("6", NULL) == -EINVAL); done();
	puts("PASS board and mode guards");

	assert(utc_window(64, 16, 16, 48, 48));
	assert(!utc_window(64, 16, U32_MAX, 32, 48));
	assert(!utc_window(64, 16, 32, U32_MAX, 48));
	assert(!utc_window(64, 16, 0, 32, 48));
	assert(!utc_window(64, 16, 16, 0, 48));
	assert(!utc_window(64, 16, 32, 33, 48));
	puts("PASS firmware response bounds, overflow and header-overlap rejection");

	locked = true;
	p.km = calloc(1, UTC_KM_SIZE); p.blob = calloc(1, UTC_MAX_BLOB);
	put_unaligned_le32(U32_MAX, p.km + 128);
	put_unaligned_le32(400, p.km + 132);
	assert(utc_save_blob(&p) == -EPROTO && p.blob_size == 0);
	puts("PASS malformed generated blob is never copied");

	u8 nonce[12];
	memset(nonce, 0x5a, sizeof(nonce));
	p.blob_size = 455; p.operation = 0; app_response = begin_response;
	assert(utc_begin(&p, true, nonce) == 0 && p.operation == 123);
	puts("PASS decrypt nonce resolves within the nested parameter-table buffer");

	u8 input[48] = {}, output[32];
	app_response = finish_response; finish_status = -30; abort_status = -28;
	reply_offset = 16; reply_length = 32;
	p.operation = 123; p.poisoned = false; app_calls = 0; memset(output, 0x69, 32);
	assert(utc_finish(&p, input, 48, output, 0, -30, "TEST_BAD_TAG") == 0);
	assert(app_calls == 2 && p.operation == 0);
	for (unsigned int i = 0; i < 32; i++) assert(output[i] == 0x69);
	puts("PASS unauthenticated plaintext withheld and failed-finish handle consumed");

	finish_status = 0; reply_offset = U32_MAX; p.operation = 123; app_calls = 0;
	assert(utc_finish(&p, input, 48, output, 32, 0, "TEST_BAD_BOUNDS") == -EPROTO);
	assert(app_calls == 2 && p.operation == 0);
	for (unsigned int i = 0; i < 32; i++) assert(output[i] == 0x69);
	puts("PASS malformed successful output withheld with operation cleanup");

	reply_offset = 16; p.operation = 123; app_calls = 0;
	assert(utc_finish(&p, input, 48, output, 32, 0, "TEST_OK") == 0);
	assert(app_calls == 2 && p.operation == 0);
	for (unsigned int i = 0; i < 32; i++) assert(output[i] == 0x5a);
	puts("PASS bounded authenticated output copied only after success");

	abort_status = 0; p.operation = 123; app_calls = 0;
	assert(utc_finish(&p, input, 48, output, 32, 0, "TEST_UNCLOSED") == -EPROTO);
	assert(app_calls == 2 && p.operation == 0);
	puts("PASS unconsumed finish handle explicitly aborted and reported");

	abort_status = -49; p.operation = 123;
	assert(utc_abort(&p, 0) == -EUCLEAN && p.poisoned);
	puts("PASS unresolved operation cleanup requires reboot");
	free(p.km); free(p.blob);

	u8 fixture[UTC_FIXTURE_MAX] = {};
	char hex[2 * UTC_FIXTURE_MAX + 3] = {}, exported[sizeof(hex)] = {};
	u32 size = UTC_FIXTURE_HEADER + 455;
	memcpy(fixture, "KMGCMT01", 8);
	put_unaligned_le32(1, fixture + 8);
	put_unaligned_le32(455, fixture + 12);
	put_unaligned_le64(0x4b4d4b44, fixture + UTC_FIXTURE_HEADER);
	assert(utc_fixture_valid(fixture, size));
	assert(!utc_fixture_valid(fixture, UTC_FIXTURE_HEADER - 1));
	assert(!utc_fixture_valid(fixture, UTC_FIXTURE_MAX + 1));
	assert(!utc_fixture_valid(fixture, size - 1));
	put_unaligned_le32(U32_MAX, fixture + 12);
	assert(!utc_fixture_valid(fixture, size));
	put_unaligned_le32(455, fixture + 12);
	fixture[8] = 2; assert(!utc_fixture_valid(fixture, size)); fixture[8] = 1;
	fixture[0] ^= 1; assert(!utc_fixture_valid(fixture, size)); fixture[0] ^= 1;
	fixture[UTC_FIXTURE_HEADER] ^= 1;
	assert(!utc_fixture_valid(fixture, size)); fixture[UTC_FIXTURE_HEADER] ^= 1;
	puts("PASS retained fixture framing, version, size and blob-magic guards");

	locked = false; compatible = true; reset(); utc_fixture_clear();
	utc_fixture_used = false; app_calls = 0; PLAN();
	assert(utc_probe_set("5", NULL) == -EBUSY && allocations == 0); done();
	assert(!utc_fixture_used && app_calls == 0);
	assert(utc_fixture_set("", NULL) == -EINVAL);
	assert(utc_fixture_set("0", NULL) == -EINVAL);
	assert(utc_fixture_set("zz", NULL) == -EINVAL);
	memset(hex, '0', sizeof(hex) - 1);
	assert(utc_fixture_set(hex, NULL) == -EINVAL);
	assert(utc_fixture_size == 0 && !utc_fixture_imported);
	puts("PASS missing fixture and malformed hex rejected without secure-world commands");

	bin2hex(hex, fixture, size); hex[2*size] = '\n'; hex[2*size+1] = 0;
	assert(utc_fixture_set(hex, NULL) == 0);
	assert(utc_fixture_size == size && utc_fixture_imported);
	assert(!memcmp(utc_fixture, fixture, size));
	assert(utc_fixture_set(hex, NULL) == -EBUSY);
	assert(utc_fixture_get(exported, NULL) == -ENODATA);
	assert(utc_probe_set("4", NULL) == -EBUSY && allocations == 0); done();
	assert(!utc_fixture_used && !memcmp(utc_fixture, fixture, size));
	puts("PASS imported fixture cannot be replaced or presented as a fresh export");

	utc_fixture_imported = false;
	assert(utc_fixture_get(exported, NULL) == 2*(int)size + 1);
	assert(!memcmp(exported, hex, 2*size+2));
	utc_probe_poisoned = true;
	assert(utc_fixture_get(exported, NULL) == -ENODATA);
	utc_fixture_used = true;
	assert(utc_fixture_set("clear\n", NULL) == 0);
	for (size_t i = 0; i < sizeof(utc_fixture); i++) assert(utc_fixture[i] == 0);
	assert(utc_fixture_size == 0 && !utc_fixture_imported && utc_fixture_used);
	utc_probe_poisoned = false;
	assert(utc_fixture_set(hex, NULL) == -EBUSY);
	assert(utc_fixture_get(exported, NULL) == -ENODATA);
	assert(utc_probe_set("4", NULL) == -EBUSY && allocations == 0); done();
	assert(utc_probe_set("5", NULL) == -EBUSY && allocations == 0); done();
	puts("PASS export bounds, poisoned-state withholding and clear preserving one-attempt guard");

	/* Full imported-fixture path: no listener calls are planned, so any
	 * registration, callback or generation command would fail this test.
	 */
	u8 *blob = fixture + UTC_FIXTURE_HEADER;
	blob[0x34] = 1; put_unaligned_le32(32, blob + 0x35);
	blob[0x39] = 1; put_unaligned_le32(256, blob + 0x3a);
	put_unaligned_le32(2, blob + 0x30);
	put_unaligned_le32(0, blob + 0x1c); put_unaligned_le32(1, blob + 0x20);
	put_unaligned_le32(1, blob + 0x52); put_unaligned_le32(32, blob + 0x3e);
	blob[0x9f] = 1; put_unaligned_le32(128, blob + 0xa0); blob[0xef] = 1;
	memset(fixture + 16, 0x5a, 12);
	memset(output, 0x5a, 32); sha256(output, 32, fixture + 76);
	app_response = reuse_response; reply_offset = 16; reply_length = 32; abort_status = -28;
	for (unsigned int bad_digest = 0; bad_digest < 2; bad_digest++) {
		reset(); utc_fixture_clear(); utc_fixture_used = false;
		reuse_configured = false; reuse_finishes = 0; PLAN();
		fixture[76] ^= bad_digest;
		bin2hex(hex, fixture, size); hex[2*size] = 0;
		assert(utc_fixture_set(hex, NULL) == 0);
		assert(utc_probe_set("5", NULL) == (bad_digest ? -EBADMSG : 0)); done();
		assert(reuse_finishes == (bad_digest ? 1 : 2));
		assert(allocations == 2 && frees == 2 && !utc_probe_poisoned);
		assert(utc_fixture_used && utc_fixture_size == 0 && !utc_fixture_imported);
		for (size_t i = 0; i < sizeof(utc_fixture); i++) assert(utc_fixture[i] == 0);
		assert(utc_probe_set("5", NULL) == -EBUSY); done();
	}
	puts("PASS complete reuse without UTC or key generation, tag rejection and consumed fixture");
	puts("PASS recovered-digest mismatch fails closed with shared-buffer cleanup");
	return 0;
}

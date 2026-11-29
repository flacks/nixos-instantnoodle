/* Host fault injection for actual patched SCM and lifecycle functions. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <limits.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef uint64_t u64;
typedef uint64_t phys_addr_t;
#define U32_MAX UINT32_MAX
#define PAGE_SIZE 4096
#define IS_ALIGNED(x, n) (((x) & ((n) - 1)) == 0)
#define check_add_overflow __builtin_add_overflow
/* ACTUAL_ARGUMENT_MACROS */
#define EXPORT_SYMBOL_GPL(...)
#define module_param_named(...)
#define MODULE_PARM_DESC(...)
#define pr_err(...) ((void)0)
#define QSEECOM_TZ_OWNER_QSEE_OS 50
#define QSEECOM_TZ_OWNER_TZ_APPS 48
#define QSEECOM_TZ_SVC_APP_ID_PLACEHOLDER 0
#define QSEECOM_TZ_OWNER_SIP 2
#define QSEECOM_TZ_SVC_INFO 6
#define QSEECOM_TZ_CMD_INFO_VERSION 3
#define QSEECOM_TZ_SVC_APP_MGR 1
#define QSEECOM_RESULT_SUCCESS 0
#define QSEECOM_RESULT_INCOMPLETE 1
#define QSEECOM_RESULT_BLOCKED_ON_LISTENER 2
#define QSEECOM_RESULT_FAILURE UINT32_MAX
#define QSEECOM_SCM_RES_APP_ID 0xee01
#define QSEECOM_SCM_RES_QSEOS_LISTENER_ID 0xee02
#define msecs_to_jiffies(ms) (ms)
#define time_after_eq(a, b) ((long)((a) - (b)) >= 0)
static unsigned long jiffies;
struct module { unsigned refs; bool dying; };
static bool try_module_get(struct module *owner)
{
	if (owner && owner->dying) return false;
	if (owner) owner->refs++;
	return true;
}
static void module_put(struct module *owner)
{
	if (owner) { assert(owner->refs); owner->refs--; }
}
struct qcom_scm_desc { unsigned owner, svc, cmd, arginfo; u64 args[10]; };
struct qcom_scm_res { u64 result[3]; };
struct qcom_scm_qseecom_resp { u64 result, resp_type, data; };
static struct { void *dev; } scm, *__scm = &scm;
static int qcom_scm_qseecom_call_lock;
static bool qcom_scm_qseecom_quarantined;
static unsigned calls, writes, reads, queries, locks, unlocks;
static int feature_transport;
static u64 feature_version;
static int transport;
static struct qcom_scm_res response;
static struct qcom_scm_desc last;
static unsigned char pool[32 * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static size_t pool_size;
static phys_addr_t pool_phys;
static bool discontinuous;
static struct { int transport; struct qcom_scm_res response; } script[300];
static struct qcom_scm_desc history[300];
static unsigned script_count, script_index;

static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; locks++; }
static void mutex_unlock(int *lock) { assert(*lock == 1); *lock = 0; unlocks++; }
#define lockdep_assert_held(lock) assert(*(lock) == 1)
static void dma_wmb(void) { assert(qcom_scm_qseecom_call_lock); writes++; }
static void dma_rmb(void) { assert(qcom_scm_qseecom_call_lock); reads++; }
static phys_addr_t qcom_tzmem_to_phys(void *ptr)
{
	uintptr_t p = (uintptr_t)ptr, base = (uintptr_t)pool;
	if (p < base || p - base >= pool_size)
		return 0;
	return pool_phys + p - base + (discontinuous && p > base ? 1 : 0);
}
static int qcom_scm_call(void *dev, const struct qcom_scm_desc *desc,
			 struct qcom_scm_res *res)
{
	(void)dev;
	assert(qcom_scm_qseecom_call_lock);
	if (desc->owner == 2 && desc->svc == 6 && desc->cmd == 3) {
		assert(desc->arginfo == 1 && desc->args[0] == 15);
		assert(writes == reads);
		queries++;
		*res = (struct qcom_scm_res){ { feature_version, 0, 0 } };
		return feature_transport;
	}
	assert(writes == reads + 1);
	calls++;
	last = *desc;
	if (script_count) {
		assert(script_index < script_count);
		history[script_index] = *desc;
		*res = script[script_index].response;
		return script[script_index++].transport;
	}
	*res = response;
	return transport;
}

static void put_unaligned_le32(u32 value, void *p)
{
	u8 *bytes = p;
	assert(qcom_scm_qseecom_call_lock);
	for (unsigned n = 0; n < 4; n++) bytes[n] = value >> (n * 8);
}

/* LIFECYCLE_HEADER */
/* ACTUAL_LOW_LEVEL_CALL */
/* LIFECYCLE_SOURCE */

static void reset(void)
{
	assert(!qcom_scm_qseecom_call_lock);
	qcom_scm_qseecom_quarantined = false; /* emulate a new boot */
	memset(qseecom_listeners, 0, sizeof(qseecom_listeners));
	jiffies = 0;
	script_count = script_index = 0;
	calls = writes = reads = queries = locks = unlocks = 0;
	feature_transport = 0;
	feature_version = 0x400000;
	transport = 0;
	pool_phys = 0x80000000;
	pool_size = sizeof(pool);
	discontinuous = false;
	response = (struct qcom_scm_res){ { 0, QSEECOM_SCM_RES_APP_ID, 9 } };
	memset(&last, 0, sizeof(last));
}

static void check_not_submitted(void *ptr, size_t mdt, size_t size)
{
	struct qcom_scm_qseecom_outcome out;
	memset(&out, 0xa5, sizeof(out));
	assert(qcom_scm_qseecom_app_load_checked(ptr, mdt, size, &out) == -EINVAL);
	assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && !out.app_id);
	assert(!out.transport_status && !out.result && !out.response_type && !out.data);
	assert(!calls && !writes && !reads && !qcom_scm_qseecom_quarantined);
}

/* COMMAND_TESTS */
/* LISTENER_TESTS */

int main(void)
{
	struct qcom_scm_qseecom_outcome out;
	struct qcom_scm_qseecom_resp raw;
	unsigned n, cases = 0;
	static const struct {
		int transport;
		u64 result, type, data;
	} unresolved[] = {
		/* First G5 load on the test handset: remapped transport error and an
		 * undocumented signed response. Preserve it; do not infer that
		 * secure-world ownership ended from an errno alone.
		 */
		{ -EINVAL, UINT64_C(0xffffffffffffffd1), 0, 0 },
		{ -EIO, 0, 0xee01, 9 },
		{ -ENOMEM, 0, 0, 0 },
		{ -EBUSY, 0, 0, 0 },
		{ 0, 1, 0xee02, 10 },
		{ 0, 2, 0xee02, 28672 },
		{ 0, 3, 0, 0 },
		{ 0, UINT64_MAX, 0, 0 },
		{ 0, 0, 0xee02, 9 },
		{ 0, 0, 0xee01, 0 },
		{ 0, 0, 0xee01, (u64)UINT32_MAX + 1 },
	};
	reset();
	check_not_submitted(NULL, 512, 4096); cases++;
	check_not_submitted(pool, 0, 4096); cases++;
	check_not_submitted(pool, 1, 0); cases++;
	check_not_submitted(pool, 4097, 4096); cases++;
	check_not_submitted(pool, 512, (u64)UINT32_MAX + 1); cases++;
	check_not_submitted((void *)(UINTPTR_MAX - 1), 1, 4096); cases++;
	check_not_submitted((void *)1, 512, 4096); cases++;
	check_not_submitted(pool, 512, sizeof(pool) + 1); cases++;
	check_not_submitted(pool + 1, 512, 4096); cases++;
	pool_phys = UINT64_MAX - 4095;
	check_not_submitted(pool, 512, 8192); cases++;
	pool_phys = 0; check_not_submitted(pool, 512, 4096); cases++;
	pool_phys = 0x80000000; discontinuous = true;
	check_not_submitted(pool, 512, 4096); cases++;
	reset();
	/* Firmware checks MDT + packed length, not packed length alone. */
	pool_size = 4096;
	check_not_submitted(pool, 512, 4096); cases++;
	reset();
	assert(qcom_scm_qseecom_app_load_checked(pool, 512, 4096, NULL) == -EINVAL);
	assert(qcom_scm_qseecom_app_shutdown_checked(1, NULL) == -EINVAL);
	assert(qcom_scm_qseecom_app_shutdown_checked(0, &out) == -EINVAL);
	assert(!calls && out.completion == QCOM_QSEECOM_NOT_SUBMITTED); cases += 3;

	reset();
	assert(!qcom_scm_qseecom_app_load_checked(pool, 512, 8192, &out));
	assert(out.app_id == 9 && out.completion == QCOM_QSEECOM_COMPLETED);
	assert(last.owner == 50 && last.svc == 1 && last.cmd == 1 && last.arginfo == 3);
	assert(last.args[0] == 512 && last.args[1] == 8192 && last.args[2] == pool_phys);
	assert(calls == 1 && writes == 1 && reads == 1); cases++;
	reset();
	response.result[2] = UINT32_MAX;
	assert(!qcom_scm_qseecom_app_load_checked(pool, 512, 4096, &out));
	assert(out.app_id == UINT32_MAX); cases++;

	reset();
	response.result[0] = QSEECOM_RESULT_FAILURE;
	assert(qcom_scm_qseecom_app_load_checked(pool, 512, 4096, &out) == -EIO);
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !out.app_id);
	assert(!qcom_scm_qseecom_quarantined); cases++;

	for (n = 0; n < sizeof(unresolved) / sizeof(unresolved[0]); n++) {
		reset(); transport = unresolved[n].transport;
		response = (struct qcom_scm_res){ { unresolved[n].result,
			unresolved[n].type, unresolved[n].data } };
		assert(qcom_scm_qseecom_app_load_checked(pool, 512, 4096, &out) == -EUCLEAN);
		assert(out.completion == QCOM_QSEECOM_UNRESOLVED && !out.app_id);
		assert(out.transport_status == transport && out.result == response.result[0]);
		assert(out.response_type == response.result[1] && out.data == response.result[2]);
		assert(qcom_scm_qseecom_quarantined && calls == 1);
		/* Includes existing callers of the actual SCM entry point. */
		mutex_lock(&qcom_scm_qseecom_call_lock);
		assert(__qcom_scm_qseecom_call(&last, &raw) == -EHOSTDOWN);
		mutex_unlock(&qcom_scm_qseecom_call_lock);
		assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EHOSTDOWN);
		assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED);
		assert(qcom_scm_qseecom_app_load_checked(pool, 512, 4096, &out) == -EHOSTDOWN);
		assert(out.completion == QCOM_QSEECOM_NOT_SUBMITTED && !out.app_id);
		assert(calls == 1 && writes == 1 && reads == 1); cases++;
	}
	reset();
	assert(!qcom_scm_qseecom_app_shutdown_checked(9, &out));
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !out.app_id);
	assert(last.owner == 50 && last.svc == 1 && last.cmd == 2);
	assert(last.arginfo == 1 && last.args[0] == 9); cases++;
	reset(); response.result[0] = QSEECOM_RESULT_FAILURE;
	assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EIO);
	assert(out.completion == QCOM_QSEECOM_COMPLETED && !qcom_scm_qseecom_quarantined); cases++;
	reset(); response.result[0] = QSEECOM_RESULT_INCOMPLETE;
	assert(qcom_scm_qseecom_app_shutdown_checked(9, &out) == -EUCLEAN);
	assert(out.completion == QCOM_QSEECOM_UNRESOLVED && qcom_scm_qseecom_quarantined); cases++;
	assert(!qcom_scm_qseecom_call_lock);
	printf("QSEECOM lifecycle: %u fault/ownership cases passed\n", cases);
	printf("QSEECOM command: %u range/ownership cases passed\n", test_send());
	printf("QSEECOM listeners: %u callback/ownership cases passed\n", test_listeners());
	return 0;
}

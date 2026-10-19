/* Host-only SCM fault injection. No firmware or device is accessed. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
typedef unsigned long long u64;
#define QCOM_SCM_SVC_INFO 6
#define QCOM_SCM_INFO_IS_CALL_AVAIL 1
#define ARM_SMCCC_OWNER_SIP 2
#define ARM_SMCCC_OWNER_SHIFT 24
#define QCOM_SCM_ARGS(n) (n)
#define SCM_SMC_FNID(s, c) (((s) << 8) | (c))
#define SMC_CONVENTION_ARM_64 2
#define PAGE_SIZE 4096
#define scnprintf snprintf
#define DEFINE_MUTEX(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define mutex_lock(p) assert(pthread_mutex_lock(p) == 0)
#define mutex_unlock(p) assert(pthread_mutex_unlock(p) == 0)
#define module_param_cb(...)
#define MODULE_PARM_DESC(...)
struct kernel_param {};
struct kernel_param_ops {
	int (*get)(char *, const struct kernel_param *);
};
struct qcom_scm_desc { u32 svc, cmd, owner, arginfo; u64 args[10]; };
struct qcom_scm_res { u64 result[3]; };
static struct { void *dev; } scm = { (void *)1 }, *__scm = &scm;
static bool board_ok = true, soc_ok = true, ready = true;
static int qcom_scm_convention = SMC_CONVENTION_ARM_64;
static unsigned int calls;
static int availability_error, query_error;
static u64 availability_value = 1, query_value = 0x40;

static bool of_machine_is_compatible(const char *name)
{
	if (!strcmp(name, "oneplus,instantnoodle")) return board_ok;
	assert(!strcmp(name, "qcom,sm8250"));
	return soc_ok;
}
static bool qcom_scm_is_available(void) { return ready; }
static int qcom_scm_call(void *dev, const struct qcom_scm_desc *desc,
			 struct qcom_scm_res *res)
{
	assert(dev == scm.dev);
	assert(desc->owner == 2 && desc->svc == 6);
	assert(++calls <= 2);
	if (calls == 1) {
		assert(desc->cmd == 1 && desc->arginfo == 1);
		assert(desc->args[0] == 0x02000604);
		for (unsigned int i = 1; i < 10; i++) assert(desc->args[i] == 0);
		/* Return a plausible value even on error: it must not enable the query. */
		res->result[0] = availability_value;
		return availability_error;
	}
	assert(desc->cmd == 4 && desc->arginfo == 0);
	for (unsigned int i = 0; i < 10; i++) assert(desc->args[i] == 0);
	res->result[0] = query_value;
	return query_error;
}

/* PROBE_SOURCE */

static void reset(void)
{
	secure_state_probe_done = false;
	secure_state_availability_ret = 0;
	secure_state_availability = 0;
	secure_state_query_ret = -ENODATA;
	secure_state_word = 0;
	calls = 0;
	availability_error = query_error = 0;
	availability_value = 1;
	query_value = 0x40;
}
static void *read_success(void *unused)
{
	char output[PAGE_SIZE];
	int length = secure_state_probe_ops.get(output, NULL);
	assert(length == (int)strlen(output));
	assert(!strcmp(output, "availability_transport=0 availability_raw=0x0000000000000001 query_transport=0 raw=0x0000000000000040\n"));
	return NULL;
}
int main(void)
{
	char output[PAGE_SIZE], repeated[PAGE_SIZE];
	pthread_t threads[16];
	for (unsigned int i = 0; i < 16; i++) assert(!pthread_create(&threads[i], NULL, read_success, NULL));
	for (unsigned int i = 0; i < 16; i++) assert(!pthread_join(threads[i], NULL));
	assert(calls == 2);
	for (unsigned int which = 0; which < 4; which++) {
		reset();
		if (which == 0) availability_error = -EIO;
		if (which == 1) availability_value = 0;
		if (which == 2) availability_value = 2;
		if (which == 3) query_error = -EINVAL;
		assert(secure_state_probe_ops.get(output, NULL) > 0);
		assert(strstr(output, "raw=unavailable\n"));
		assert(calls == (which == 3 ? 2u : 1u));
		assert(secure_state_probe_ops.get(repeated, NULL) > 0);
		assert(!strcmp(output, repeated));
		assert(calls == (which == 3 ? 2u : 1u));
	}
	reset(); query_value = 0;
	assert(secure_state_probe_ops.get(output, NULL) > 0);
	assert(strstr(output, "query_transport=0 raw=0x0000000000000000\n"));
	reset(); query_value = 0x100000040ULL;
	assert(secure_state_probe_ops.get(output, NULL) > 0);
	assert(strstr(output, "raw=0x0000000100000040\n"));
	reset(); board_ok = false;
	assert(secure_state_probe_ops.get(output, NULL) == -ENODEV && !calls);
	board_ok = true; soc_ok = false;
	assert(secure_state_probe_ops.get(output, NULL) == -ENODEV && !calls);
	soc_ok = true; ready = false;
	assert(secure_state_probe_ops.get(output, NULL) == -EAGAIN && !calls);
	ready = true; qcom_scm_convention = 1;
	assert(secure_state_probe_ops.get(output, NULL) == -EOPNOTSUPP && !calls);
	qcom_scm_convention = SMC_CONVENTION_ARM_64;
	read_success(NULL);
	assert(calls == 2);
	puts("PASS: concurrent caching, four transport/availability failures, zero/high words, board/readiness/ABI guards (11 cases)");
}

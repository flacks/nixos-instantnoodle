/* Compile the actual caller against ownership-checking hardware/SCM doubles. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <errno.h>
#include <stdarg.h>
typedef uint8_t u8;
typedef uint32_t u32;
typedef unsigned long long u64;
#define __init
#define __exit
#define module_param(...)
#define MODULE_PARM_DESC(...)
#define module_init(...)
#define module_exit(...)
#define MODULE_LICENSE(...)
#define MODULE_DESCRIPTION(...)
#define THIS_MODULE ((void *)1)
#define GFP_KERNEL 0
#define SHA256_DIGEST_SIZE 32
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define PAGE_SIZE 4096UL
#define U32_MAX UINT32_MAX
#define PAGE_ALIGN(n) (((n) + 4095UL) & ~4095UL)
#define QCOM_TZMEM_POLICY_STATIC 1
#define IS_ERR(p) ((uintptr_t)(p) >= (uintptr_t)-4095)
#define PTR_ERR(p) ((int)(intptr_t)(p))
#define ERR_PTR(e) ((void *)(intptr_t)(e))
static void logmsg(const char *format, ...) { (void)format; }
#define pr_info logmsg
#define pr_err logmsg
struct firmware { size_t size; const u8 *data; };
struct qcom_tzmem_pool { unsigned unused; };
struct qcom_tzmem_pool_config { size_t initial_size; unsigned policy; };
static struct { int dev; } platform, *pdev = &platform;
static int sensor_id;
static int board_acquire(void);
static int identify(bool observe);
static int power_on(void);
static int board_release(void);
static int request_firmware_direct(const struct firmware **fw, const char *name, void *dev);
static void release_firmware(const struct firmware *fw);
static void sha256(const u8 *data, size_t len, u8 *digest);
static struct qcom_tzmem_pool *qcom_tzmem_pool_new(const struct qcom_tzmem_pool_config *config);
static void *qcom_tzmem_alloc(struct qcom_tzmem_pool *p, size_t size, int flags);
static void qcom_tzmem_free(void *ptr);
static void qcom_tzmem_pool_free(struct qcom_tzmem_pool *p);
static void memzero_explicit(void *ptr, size_t n);
static void __module_get(void *module);
static int qcom_scm_qseecom_app_get_id(const char *name, u32 *id);
static u32 get_unaligned_le32(const void *ptr)
{
 const u8 *p = ptr;
 return p[0] | (u32)p[1] << 8 | (u32)p[2] << 16 | (u32)p[3] << 24;
}
static void put_unaligned_le32(u32 n, void *ptr)
{
 u8 *p = ptr;
 for (unsigned i = 0; i < 4; i++) p[i] = n >> (8 * i);
}
static void put_unaligned_le64(u64 n, void *ptr)
{
 u8 *p = ptr;
 for (unsigned i = 0; i < 8; i++) p[i] = n >> (8 * i);
}
static u64 ktime_get_real_ns(void) { return 1700000000123000000ULL; }
/* LIFECYCLE_HEADER */
/* ACTUAL_CALLER */

static u8 firmware_bytes[G5_IMAGE_SIZE], image_bytes[G5_IMAGE_SIZE + G5_MDT_SIZE];
static size_t image_capacity;
static u8 command_bytes[2 * PAGE_SIZE] __attribute__((aligned(PAGE_SIZE)));
static bool command_owned, command_allocation_fails;
static unsigned command_calls;
static int feature_result, command_result, fail_command;
static u32 feature_version;
static unsigned reply_kind;
static enum qcom_scm_qseecom_completion command_completion;
static struct firmware fw;
static struct qcom_tzmem_pool allocation;
static bool board_owned, powered, firmware_owned, pool_owned, image_owned;
static bool app_owned, pending;
static unsigned load_calls, shutdown_calls, pins, releases, power_calls, acquire_calls;
static int acquire_error, identify_error, lookup_result, firmware_error, pool_error;
static int power_error, restore_error, load_result, shutdown_result;
static bool allocation_fails, corrupt_digest;
static enum qcom_scm_qseecom_completion load_completion, shutdown_completion;

static int board_acquire(void) { acquire_calls++; board_owned = true; return acquire_error; }
static int identify(bool observe) { assert(board_owned && !observe); return identify_error; }
static int power_on(void) { assert(board_owned && image_owned); power_calls++; powered = true; return power_error; }
static int board_release(void)
{
	assert(!pending && !app_owned);
	releases++;
	if (!restore_error) { powered = false; board_owned = false; }
	return restore_error;
}
static int request_firmware_direct(const struct firmware **firmware, const char *name, void *dev)
{
	assert(board_owned && !powered && dev == &pdev->dev);
	assert(!strcmp(name, G5_FIRMWARE));
	if (firmware_error) return firmware_error;
	firmware_owned = true; *firmware = &fw; return 0;
}
static void release_firmware(const struct firmware *firmware)
{
	assert(firmware == &fw && firmware_owned); firmware_owned = false;
}
static void sha256(const u8 *data, size_t len, u8 *digest)
{
	assert(firmware_owned && data == fw.data && len == G5_IMAGE_SIZE);
	memcpy(digest, image_digest, 32); if (corrupt_digest) digest[0] ^= 1;
}
static struct qcom_tzmem_pool *qcom_tzmem_pool_new(const struct qcom_tzmem_pool_config *config)
{
	assert(firmware_owned && config->initial_size >= PAGE_ALIGN(G5_IMAGE_SIZE + G5_MDT_SIZE));
	assert(config->policy == QCOM_TZMEM_POLICY_STATIC);
 assert(config->initial_size == PAGE_ALIGN(G5_STAGING_SIZE) + (detect ? 2 * PAGE_SIZE : 0));
	if (pool_error) return ERR_PTR(pool_error);
	pool_owned = true; return &allocation;
}
static void *qcom_tzmem_alloc(struct qcom_tzmem_pool *p, size_t size, int flags)
{
	assert(pool_owned && p == &allocation && size <= sizeof(image_bytes) && flags == GFP_KERNEL);
	if (size == 2 * PAGE_SIZE) {
  assert(image_owned && !command_owned);
  if (command_allocation_fails) return NULL;
  command_owned = true; return command_bytes;
 }
 if (allocation_fails) return NULL;
	image_capacity = size;
	image_owned = true; return image_bytes;
}
static void memzero_explicit(void *ptr, size_t size)
{
	assert(!pending && !app_owned);
 if (ptr == command_bytes) assert(command_owned && size == 2 * PAGE_SIZE);
 else assert(image_owned && ptr == image_bytes && size == image_capacity);
	memset(ptr, 0, size);
}
static void qcom_tzmem_free(void *ptr)
{
	assert(!pending && !app_owned);
 if (ptr == command_bytes) {
  assert(command_owned);
  for (unsigned i = 0; i < sizeof(command_bytes); i++) assert(!command_bytes[i]);
  command_owned = false;
 } else { assert(image_owned && ptr == image_bytes); image_owned = false; }
}
static void qcom_tzmem_pool_free(struct qcom_tzmem_pool *p)
{
	assert(pool_owned && p == &allocation && !image_owned && !command_owned && !pending && !app_owned); pool_owned = false;
}
static void __module_get(void *module) { assert(module == THIS_MODULE); pins++; }
static int qcom_scm_qseecom_app_get_id(const char *name, u32 *id)
{
	assert(!strcmp(name, "gfp9608") && board_owned && !powered);
	*id = 27; return lookup_result;
}
int qcom_scm_qseecom_app_load_checked(void *ptr, size_t mdt, size_t size,
				    struct qcom_scm_qseecom_outcome *out)
{
	assert(powered && image_owned && !firmware_owned && ptr == image_bytes);
	assert(mdt == G5_MDT_SIZE && size == G5_IMAGE_SIZE);
	/* Match the observed firmware range check, including zeroed extra bytes. */
	assert(image_capacity >= mdt + size);
	for (size_t n = size; n < mdt + size; n++) assert(image_bytes[n] == 0);
	assert(!memcmp(ptr, firmware_bytes, size));
	load_calls++;
	*out = (struct qcom_scm_qseecom_outcome){ .completion = load_completion };
	if (load_completion == QCOM_QSEECOM_UNRESOLVED) pending = true;
	if (!load_result) { app_owned = true; out->app_id = 42; }
	return load_result;
}
int qcom_scm_qseecom_app_shutdown_checked(u32 id, struct qcom_scm_qseecom_outcome *out)
{
	assert(app_owned && powered && id == 42 && image_owned);
	shutdown_calls++;
	*out = (struct qcom_scm_qseecom_outcome){ .completion = shutdown_completion };
	if (shutdown_completion == QCOM_QSEECOM_UNRESOLVED) pending = true;
	if (!shutdown_result && shutdown_completion == QCOM_QSEECOM_COMPLETED) app_owned = false;
	return shutdown_result;
}
int qcom_scm_qseecom_whitelist_version(u32 *version)
{
 assert(board_owned && !powered && !app_owned);
 *version = feature_result ? 0 : feature_version;
 return feature_result;
}
int qcom_scm_qseecom_app_send_mod32_checked(u32 id,
 void *request, size_t request_size, void *response, size_t response_size,
 void *whitelist, const struct qcom_scm_qseecom_ref32 *refs,
 unsigned count, struct qcom_scm_qseecom_outcome *out)
{
 u8 *outer = request, *nested = refs[0].buffer;
 assert(id == 42 && app_owned && powered && command_owned && image_owned);
 assert(outer == command_bytes && request == response && request_size == 64 && response_size == 64);
 assert(whitelist == command_bytes + 64 && count == 1 && refs[0].offset == 0);
 /* Stock ION supplies a separate page and whitelists its full extent. */
 assert(nested == command_bytes + PAGE_SIZE && refs[0].size == PAGE_SIZE);
 assert((uintptr_t)nested % PAGE_SIZE == 0);
 /* Stock HalContext::init wakes the bus before preparation and detection. */
 static const u32 ids[] = { 9, 0, 1, 2, 0, 3, 101 }, lengths[] = { 32, 28, 44, 272, 40, 56, 80 };
 unsigned logical_step = command_calls + (!algorithm && command_calls >= 4 ? 1 : 0);
 unsigned expected_commands = 3 + initialize + algorithm + (capture ? 2 : 0);
 assert(command_calls < expected_commands);
 assert(get_unaligned_le32(outer + 8) == lengths[logical_step]);
 assert(get_unaligned_le32(outer + 12) == command_calls + 1);
 assert(get_unaligned_le32(outer + 24) == 0 && get_unaligned_le32(outer + 28) == U32_MAX);
 for (unsigned i = 32; i < 64; i++) assert(!outer[i]);
 assert(get_unaligned_le32(nested) == 0 && get_unaligned_le32(nested + 4) == (logical_step == 4 ? 1001U : 1002U));
 assert(get_unaligned_le32(nested + 8) == ids[logical_step] && get_unaligned_le32(nested + 12) == U32_MAX);
 /* Literal stock packet tails, independently checked byte-for-byte. */
 u8 tail[PAGE_SIZE] = {0};
 if (command_calls == 3) tail[268] = 1;
 if (logical_step == 5) {
  assert(!algorithm || algorithm_initialized);
  assert(initialized && detected && !frame_read);
  tail[28] = 1; tail[32] = 1; tail[40] = 1;
 }
 if (logical_step == 6) {
  assert(!algorithm || algorithm_initialized);
  assert(initialized && detected && !frame_read);
  tail[32] = 1;
  tail[44] = 0x1c; tail[45] = 2; tail[48] = 0x76; tail[49] = 7;
  tail[52] = 0x1c; tail[53] = 2; tail[56] = 0x76; tail[57] = 7;
  tail[62] = 0xa8; tail[63] = 0x42; tail[64] = 0x7f;
 }
 for (unsigned i = 16; i < PAGE_SIZE; i++) assert(nested[i] == tail[i]);
 if (logical_step == 4) assert(initialized && !algorithm_initialized && !frame_read);
 bool failing = (int)command_calls == fail_command;
 command_calls++;
 *out = (struct qcom_scm_qseecom_outcome){ .completion = failing ? command_completion : QCOM_QSEECOM_COMPLETED };
 if (out->completion == QCOM_QSEECOM_UNRESOLVED) pending = true;
 if (failing && command_result) return command_result;
 if (failing && reply_kind == 9) {
  /* Hardware after page separation: preparation passed; SPI transfer failed. */
  put_unaligned_le32(0x401, outer + 28);
  put_unaligned_le32(0x401, nested + 12);
  return 0;
 }
 if (failing && reply_kind == 8) {
  /* Exact hardware reply: outer failure before nested dispatch. */
  put_unaligned_le32(0x3f4, outer + 28);
  return 0;
 }
 if (failing && reply_kind == 1) return 0; /* Neither status was written. */
 put_unaligned_le32(failing && reply_kind == 2 ? 0x3f4 : 0, outer + 28);
 put_unaligned_le32(failing && reply_kind == 3 ? 0x458 : 0, nested + 12);
 if (command_calls == 3) {
  put_unaligned_le32(3, nested + 28);
  put_unaligned_le32(failing && reply_kind == 4 ? 2 : failing && reply_kind == 16 ? 1 : 0, nested + 32);
  put_unaligned_le32(failing && reply_kind == 5 ? 0 : 182, nested + 36);
  put_unaligned_le32(132, nested + 40);
 }
 if (command_calls == 4) {
  assert(detected && !initialized);
  put_unaligned_le32(failing && reply_kind == 10 ? 3 : 2, nested + 184);
  put_unaligned_le32(failing && reply_kind == 11 ? 2 : 1, nested + 192);
  memset(nested + 199, 0xb1, 64); /* Private output must be wiped on release. */
  put_unaligned_le32(failing && reply_kind == 12 ? 65 : failing && reply_kind == 13 ? 0 : 64, nested + 264);
  if (failing && reply_kind == 14) put_unaligned_le32(0, nested + 268);
  if (failing && reply_kind == 15) nested[28 + 0x77] = 1;
 }
 if (logical_step == 4) {
  put_unaligned_le32(failing && reply_kind == 17 ? 2 : 1, nested + 28);
  put_unaligned_le32(failing && reply_kind == 18 ? 0 : 120, nested + 32);
  put_unaligned_le32(failing && reply_kind == 19 ? 0 : 180, nested + 36);
 }
 if (failing && reply_kind == 20) put_unaligned_le32(1002, nested + 4);
 if (failing && reply_kind == 21) put_unaligned_le32(1, nested + 8);
 if (failing && reply_kind == 6) put_unaligned_le32(1000, nested + 4);
 if (failing && reply_kind == 7) out->completion = QCOM_QSEECOM_NOT_SUBMITTED;
 return 0;
}
static void reset(void)
{
	/* New simulated boot: retained resources are never released by a retry. */
	board_owned = powered = firmware_owned = pool_owned = image_owned = false;
 command_owned = command_allocation_fails = false;
 command_calls = 0; fail_command = -1; feature_result = command_result = 0;
 feature_version = 0x400000; command_completion = QCOM_QSEECOM_COMPLETED;
 reply_kind = 0; detect = detected = initialize = initialized = capture = frame_read = false; command_memory = NULL;
 algorithm = algorithm_initialized = false;
 algorithm_flags = algorithm_width = algorithm_height = 0;
 sensor_class = sensor_type = sensor_width = sensor_height = 0;
 memset(command_bytes, 0xa5, sizeof(command_bytes));
	app_owned = pending = retained = false; app_id = 0; pool = NULL; image = NULL;
	load_calls = shutdown_calls = pins = releases = power_calls = acquire_calls = 0;
	acquire_error = identify_error = firmware_error = pool_error = 0;
	power_error = restore_error = load_result = shutdown_result = 0;
	allocation_fails = corrupt_digest = false; sensor_id = 1; lookup_result = -ENOENT;
	load_completion = shutdown_completion = QCOM_QSEECOM_COMPLETED;
	run = true; result = -EINPROGRESS;
	fw = (struct firmware){ .data = firmware_bytes, .size = G5_IMAGE_SIZE };
	memset(firmware_bytes, 0x5a, sizeof(firmware_bytes));
	memset(image_bytes, 0xa5, sizeof(image_bytes));
	image_capacity = 0;
}
static void clean_failure(int expected)
{
	assert(app_probe_init() == expected && result == expected);
	assert(!firmware_owned && !pool_owned && !image_owned && !board_owned && !powered);
	assert(!retained && !pins && !load_calls && !shutdown_calls && releases == 1);
}
int main(void)
{
	unsigned cases = 0;
	reset(); run = false; assert(app_probe_init() == -EPERM && !acquire_calls); cases++;
	reset(); acquire_error = -EBUSY; clean_failure(-EBUSY); cases++;
	reset(); identify_error = -EIO; clean_failure(-EIO); cases++;
	reset(); sensor_id = 0; clean_failure(-ENODEV); cases++;
	reset(); lookup_result = 0; clean_failure(-EBUSY); cases++;
	reset(); lookup_result = -EHOSTDOWN; clean_failure(-EHOSTDOWN); cases++;
	reset(); firmware_error = -ENOENT; clean_failure(-ENOENT); cases++;
	reset(); fw.size--; clean_failure(-EBADMSG); assert(!power_calls); cases++;
	reset(); corrupt_digest = true; clean_failure(-EBADMSG); assert(!power_calls); cases++;
	reset(); pool_error = -ENOMEM; clean_failure(-ENOMEM); cases++;
	reset(); allocation_fails = true; clean_failure(-ENOMEM); cases++;
	reset(); power_error = -EIO; clean_failure(-EIO); cases++;
	reset(); load_result = -EIO;
	assert(app_probe_init() == -EIO && !retained && !pins && releases == 1 && !shutdown_calls); cases++;
	reset(); load_result = -EINVAL; load_completion = QCOM_QSEECOM_NOT_SUBMITTED;
	assert(app_probe_init() == -EINVAL && !retained && releases == 1 && !shutdown_calls); cases++;
	reset(); load_result = -EUCLEAN; load_completion = QCOM_QSEECOM_UNRESOLVED;
	assert(app_probe_init() == 0 && retained && pins == 1 && pending);
	assert(!releases && !shutdown_calls && powered && image_owned && pool_owned); cases++;
	for (unsigned n = 0; n < 3; n++) {
		reset(); shutdown_result = -EIO;
		shutdown_completion = n == 0 ? QCOM_QSEECOM_COMPLETED :
			n == 1 ? QCOM_QSEECOM_NOT_SUBMITTED : QCOM_QSEECOM_UNRESOLVED;
		assert(app_probe_init() == 0 && retained && pins == 1 && app_id == 42);
		assert(app_owned && powered && image_owned && pool_owned && !releases);
		assert(load_calls == 1 && shutdown_calls == 1); cases++;
	}
	reset(); assert(!app_probe_init() && !retained && !pins && !app_id && !result);
	assert(load_calls == 1 && shutdown_calls == 1 && releases == 1);
	assert(!powered && !board_owned && !image_owned && !pool_owned && !firmware_owned);
	app_probe_exit(); cases++;
	reset(); restore_error = -EIO;
	assert(!app_probe_init() && retained && pins == 1 && result == -EIO);
	assert(board_owned && !image_owned && !pool_owned && !app_id); cases++;
	printf("G5 caller: %u resource-lifetime cases passed\n", cases);
 cases = 0;
 reset(); detect = true;
 assert(!app_probe_init() && detected && command_calls == 3 && shutdown_calls == 1);
 assert(!command_owned && !image_owned && !pool_owned && !board_owned);
 assert(sensor_type == 3 && sensor_class == 0 && sensor_width == 182 && sensor_height == 132); cases++;
 reset(); detect = true; command_allocation_fails = true;
 clean_failure(-ENOMEM); assert(!command_owned); cases++;
 reset(); detect = true; feature_result = -EIO; clean_failure(-EIO); cases++;
 reset(); detect = true; feature_version = 0x3fffff; clean_failure(-EOPNOTSUPP); cases++;
 for (int stage = 0; stage < 3; stage++) {
  reset(); detect = true; fail_command = stage; command_result = -EIO;
  assert(app_probe_init() == -EIO && result == -EIO && command_calls == (unsigned)stage + 1);
  assert(shutdown_calls == 1 && !command_owned && !app_owned && !retained && !detected); cases++;
  reset(); detect = true; fail_command = stage; command_result = -EINVAL;
  command_completion = QCOM_QSEECOM_NOT_SUBMITTED;
  assert(app_probe_init() == -EINVAL && shutdown_calls == 1 && !retained && !command_owned); cases++;
  reset(); detect = true; fail_command = stage; command_result = -EUCLEAN;
  command_completion = QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && retained && pins == 1 && pending);
  assert(command_owned && image_owned && pool_owned && powered && app_owned && !shutdown_calls); cases++;
 }
 for (int stage = 0; stage < 3; stage++) {
  reset(); detect = true; fail_command = stage; reply_kind = 8;
  assert(app_probe_init() == -EREMOTEIO && result == -EREMOTEIO && !detected);
  assert(command_calls == (unsigned)stage + 1 && shutdown_calls == 1);
  assert(!command_owned && !app_owned && !image_owned && !pool_owned && !board_owned); cases++;
 }
 reset(); detect = true; fail_command = 2; reply_kind = 9;
 assert(app_probe_init() == -EREMOTEIO && result == -EREMOTEIO && !detected);
 assert(command_calls == 3 && shutdown_calls == 1);
 assert(!command_owned && !app_owned && !image_owned && !pool_owned && !board_owned && !retained); cases++;
 /* A terminal wake failure must stop before preparation or detection. */
 reset(); detect = true; fail_command = 0; reply_kind = 9;
 assert(app_probe_init() == -EREMOTEIO && result == -EREMOTEIO && !detected);
 assert(command_calls == 1 && shutdown_calls == 1);
 assert(!command_owned && !app_owned && !image_owned && !pool_owned && !board_owned && !retained); cases++;
 for (unsigned kind = 1; kind <= 7; kind++) {
  reset(); detect = true; fail_command = 2; reply_kind = kind;
  assert(app_probe_init() < 0 && !detected && shutdown_calls == 1);
  assert(!command_owned && !app_owned && !retained); cases++;
 }
 reset(); detect = true; shutdown_result = -EIO;
 assert(!app_probe_init() && retained && command_owned && image_owned && app_owned && powered); cases++;
 printf("G5 detection: %u protocol/lifetime cases passed\n", cases);
 cases = 0;
 reset(); initialize = true;
 assert(app_probe_init() == -EINVAL && !acquire_calls && !load_calls && !command_calls); cases++;
 reset(); detect = initialize = true;
 assert(!app_probe_init() && detected && initialized && command_calls == 4 && shutdown_calls == 1);
 assert(sensor_type == 3 && sensor_class == 0 && sensor_width == 182 && sensor_height == 132);
 assert(!command_owned && !image_owned && !pool_owned && !board_owned && !retained); cases++;
 for (int stage = 0; stage < 4; stage++) {
  reset(); detect = initialize = true; fail_command = stage; command_result = -EIO;
  assert(app_probe_init() == -EIO && !initialized && command_calls == (unsigned)stage + 1);
  assert(shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
  reset(); detect = initialize = true; fail_command = stage; command_result = -EUCLEAN;
  command_completion = QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && !initialized && retained && pending && pins == 1);
  assert(command_owned && image_owned && pool_owned && powered && app_owned && !shutdown_calls); cases++;
 }
 for (unsigned kind = 1; kind <= 15; kind++) {
  if (kind == 4 || kind == 5) continue; /* Detection geometry failures above. */
  reset(); detect = initialize = true; fail_command = 3; reply_kind = kind;
  assert(app_probe_init() < 0 && detected && !initialized && shutdown_calls == 1);
  assert(!command_owned && !app_owned && !retained); cases++;
 }
 reset(); detect = initialize = true; fail_command = 3;
 command_result = -EINVAL; command_completion = QCOM_QSEECOM_NOT_SUBMITTED;
 assert(app_probe_init() == -EINVAL && detected && !initialized && shutdown_calls == 1);
 assert(!command_owned && !app_owned && !retained); cases++;
 reset(); detect = initialize = true; shutdown_result = -EIO;
 assert(!app_probe_init() && initialized && retained && command_owned && image_owned && app_owned && powered); cases++;
 reset(); detect = initialize = true; fail_command = 2; reply_kind = 16;
 assert(app_probe_init() == -EOPNOTSUPP && detected && !initialized);
 assert(command_calls == 3 && shutdown_calls == 1 && !retained && !command_owned); cases++;
 printf("G5 initialization: %u protocol/lifetime cases passed\n", cases);

 cases = 0;
 for (unsigned mode = 0; mode < 3; mode++) {
  reset(); capture = true;
  detect = mode == 1; initialize = mode == 2;
  assert(app_probe_init() == -EINVAL && !acquire_calls && !load_calls && !command_calls); cases++;
 }
 reset(); detect = initialize = capture = true;
 assert(!app_probe_init() && initialized && frame_read && command_calls == 6);
 assert(shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
 for (int stage = 0; stage < 6; stage++) {
  reset(); detect = initialize = capture = true; fail_command = stage; command_result = -EIO;
  assert(app_probe_init() == -EIO && !frame_read && command_calls == (unsigned)stage + 1);
  assert(shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
  reset(); detect = initialize = capture = true; fail_command = stage; command_result = -EINVAL;
  command_completion = QCOM_QSEECOM_NOT_SUBMITTED;
  assert(app_probe_init() == -EINVAL && !frame_read && shutdown_calls == 1 && !retained && !command_owned); cases++;
  reset(); detect = initialize = capture = true; fail_command = stage; command_result = -EUCLEAN;
  command_completion = QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && !frame_read && retained && pending && pins == 1);
  assert(command_owned && image_owned && pool_owned && powered && app_owned && !shutdown_calls); cases++;
 }
 for (int stage = 4; stage < 6; stage++) {
  for (unsigned kind = 1; kind <= 9; kind++) {
   if (kind == 4 || kind == 5) continue;
   reset(); detect = initialize = capture = true; fail_command = stage; reply_kind = kind;
   assert(app_probe_init() < 0 && initialized && !frame_read && shutdown_calls == 1);
   assert(command_calls == (unsigned)stage + 1 && !command_owned && !app_owned && !retained); cases++;
  }
 }
 for (unsigned n = 0; n < 3; n++) {
  reset(); detect = initialize = capture = true; shutdown_result = -EIO;
  shutdown_completion = n == 0 ? QCOM_QSEECOM_COMPLETED : n == 1 ? QCOM_QSEECOM_NOT_SUBMITTED : QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && frame_read && retained && command_owned && image_owned && app_owned && powered); cases++;
 }
 printf("G5 frame read: %u protocol/lifetime cases passed\n", cases);

 cases = 0;
 for (unsigned mode = 0; mode < 3; mode++) {
  reset(); algorithm = true; detect = mode == 1; initialize = mode == 2;
  assert(app_probe_init() == -EINVAL && !acquire_calls && !command_calls); cases++;
 }
 for (unsigned with_capture = 0; with_capture < 2; with_capture++) {
  reset(); detect = initialize = algorithm = true; capture = with_capture;
  assert(!app_probe_init() && algorithm_initialized && frame_read == capture);
  assert(algorithm_flags == 1 && algorithm_width == 120 && algorithm_height == 180);
  assert(command_calls == (with_capture ? 7U : 5U));
  assert(shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
 }
 for (int stage = 0; stage < 7; stage++) {
  reset(); detect = initialize = algorithm = capture = true; fail_command = stage;
  command_result = -EIO;
  assert(app_probe_init() == -EIO && !frame_read && command_calls == (unsigned)stage + 1);
  assert(algorithm_initialized == (stage > 4));
  assert(shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
  reset(); detect = initialize = algorithm = capture = true; fail_command = stage;
  command_result = -EINVAL; command_completion = QCOM_QSEECOM_NOT_SUBMITTED;
  assert(app_probe_init() == -EINVAL && !frame_read && shutdown_calls == 1 && !retained && !command_owned); cases++;
  reset(); detect = initialize = algorithm = capture = true; fail_command = stage;
  command_result = -EUCLEAN; command_completion = QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && !frame_read && retained && pending && pins == 1);
  assert(command_owned && image_owned && pool_owned && powered && app_owned && !shutdown_calls); cases++;
 }
 for (unsigned kind = 1; kind <= 21; kind++) {
  if ((kind >= 4 && kind <= 5) || (kind >= 10 && kind <= 16)) continue;
  reset(); detect = initialize = algorithm = capture = true; fail_command = 4; reply_kind = kind;
  assert(app_probe_init() < 0 && initialized && !algorithm_initialized && !frame_read);
  assert(command_calls == 5 && shutdown_calls == 1 && !retained && !command_owned && !app_owned); cases++;
 }
 for (unsigned n = 0; n < 3; n++) {
  reset(); detect = initialize = algorithm = true; shutdown_result = -EIO;
  shutdown_completion = n == 0 ? QCOM_QSEECOM_COMPLETED : n == 1 ? QCOM_QSEECOM_NOT_SUBMITTED : QCOM_QSEECOM_UNRESOLVED;
  assert(!app_probe_init() && algorithm_initialized && retained && command_owned && image_owned && app_owned && powered); cases++;
 }
 printf("G5 algorithm initialization: %u protocol/lifetime cases passed\n", cases);

 return 0;
}

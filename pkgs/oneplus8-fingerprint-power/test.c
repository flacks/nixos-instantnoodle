#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdint.h>
#include <errno.h>
typedef uint32_t u32;
#define DEFINE_MUTEX(n) int n
#define module_param(...)
#define pr_err(...) ((void)0)
#define THIS_MODULE ((void *)1)
#define CAP_SYS_ADMIN 1
#define ONEPLUS8_FP_POWER_ON 0x4780
#define ONEPLUS8_FP_POWER_OFF 0x4781
struct inode {
	int dummy;
};
struct file {
	int dummy;
};
static bool allowed = true;
static int pins, lookup = -ENOENT, acquire_error, identify_error, power_error,
		 release_error;
static int acquires, releases, powered_up, sensor_id = 1;
static bool capable(int cap)
{
	assert(cap == 1);
	return allowed;
}
static void mutex_lock(int *lock)
{
	assert(!*lock);
	*lock = 1;
}
static void mutex_unlock(int *lock)
{
	assert(*lock);
	*lock = 0;
}
static void __module_get(void *m)
{
	assert(m);
	pins++;
}
static void module_put(void *m)
{
	assert(m && pins > 0);
	pins--;
}
static int qcom_scm_qseecom_app_get_id(const char *name, u32 *id)
{
	(void)name;
	(void)id;
	return lookup;
}
static int board_acquire(void)
{
	acquires++;
	return acquire_error;
}
static int identify(bool observe)
{
	assert(!observe);
	return identify_error;
}
static int power_on(void)
{
	powered_up++;
	return power_error;
}
static int board_release(void)
{
	releases++;
	return release_error;
}
/* POWER_SOURCE */
static void reset(void)
{
	assert(!control_lock);
	opened = attempted = owned = powered = false;
	pins = acquires = releases = powered_up = 0;
	lookup = -ENOENT;
	acquire_error = identify_error = power_error = release_error = 0;
	sensor_id = 1;
	allowed = true;
}
int main(void)
{
	reset();
	allowed = false;
	assert(control_open(NULL, NULL) == -EPERM);
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_ON, 0) == -EPERM);
	allowed = true;
	assert(!control_open(NULL, NULL));
	assert(control_open(NULL, NULL) == -EBUSY);
	assert(control_ioctl(NULL, 0, 0) == -ENOTTY);
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_ON, 1) == -EINVAL);
	assert(!acquires && !pins);
	assert(!control_ioctl(NULL, ONEPLUS8_FP_POWER_ON, 0));
	assert(owned && powered && pins == 1 && acquires == 1 &&
	       powered_up == 1);
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_ON, 0) == -EALREADY);
	assert(!control_release(NULL, NULL));
	assert(owned && powered && pins == 1 && !releases);
	assert(!control_open(NULL, NULL));
	lookup = 0;
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0) == -EBUSY &&
	       !releases);
	lookup = -EHOSTDOWN;
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0) == -EHOSTDOWN &&
	       !releases);
	lookup = -ENOENT;
	release_error = -EIO;
	assert(control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0) == -EIO && owned &&
	       pins == 1);
	release_error = 0;
	assert(!control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0));
	assert(!owned && !powered && !attempted && !pins && releases == 2);
	assert(!control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0) && releases == 2);
	assert(!control_release(NULL, NULL));
	assert(!control_open(NULL, NULL));
	assert(!control_ioctl(NULL, ONEPLUS8_FP_POWER_ON, 0));
	assert(owned && powered && attempted && pins == 1 && acquires == 2);
	assert(!control_ioctl(NULL, ONEPLUS8_FP_POWER_OFF, 0));
	assert(!owned && !powered && !attempted && !pins && releases == 3);
	for (int stage = 0; stage < 4; stage++) {
		reset();
		if (!stage)
			acquire_error = -EIO;
		if (stage == 1)
			identify_error = -EIO;
		if (stage == 2)
			sensor_id = 0;
		if (stage == 3)
			power_error = -EIO;
		assert(start_power() < 0 && attempted && !owned && !pins &&
		       releases == 1);
		assert(start_power() == -EALREADY && acquires == 1);
	}
	reset();
	lookup = 0;
	assert(start_power() == -EBUSY && !attempted && !acquires);
	reset();
	acquire_error = release_error = -EIO;
	assert(start_power() == -EIO && owned && pins == 1 && !powered);
	puts("Power reuse, failed initialization, abandoned client and retryable cleanup passed");
}

/* SPDX-License-Identifier: GPL-2.0-only */
/* Host harness: controlled scheduling at pin/clear boundaries, no sleeps. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <stdatomic.h>
#include <string.h>

#define DRM_FORMAT_MAX_PLANES 4
typedef atomic_int atomic_t;
typedef atomic_int refcount_t;
#define atomic_inc_return(p) (atomic_fetch_add((p), 1) + 1)
#define atomic_dec_return(p) (atomic_fetch_sub((p), 1) - 1)
#define refcount_inc(p) ((void)atomic_fetch_add((p), 1))
#define refcount_dec(p) ((void)atomic_fetch_sub((p), 1))
#define drm_dbg_state(...) ((void)0)
#define to_msm_framebuffer(p) ((struct msm_framebuffer *)(p))

struct mutex { pthread_mutex_t value; };
struct drm_gpuvm { int unused; };
struct msm_kms { struct drm_gpuvm *vm; };
struct msm_drm_private { struct msm_kms *kms; };
struct drm_device { struct msm_drm_private *dev_private; };
struct drm_format_info { int num_planes; };
struct drm_gem_object { int id, pins, refs; };
struct drm_framebuffer {
	struct drm_device *dev;
	struct drm_format_info *format;
	struct drm_gem_object *obj[DRM_FORMAT_MAX_PLANES];
	int width, height;
};

static enum { NONE, CLEANUP, PREPARE } scenario;
static pthread_mutex_t schedule_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t schedule_changed = PTHREAD_COND_INITIALIZER;
static bool first_paused, release_first, second_blocked, second_done;
static _Thread_local int actor;
static int fail_plane = -1;
static uint64_t second_iova;

static void pause_first(void)
{
	pthread_mutex_lock(&schedule_lock);
	first_paused = true;
	pthread_cond_broadcast(&schedule_changed);
	while (!release_first)
		pthread_cond_wait(&schedule_changed, &schedule_lock);
	pthread_mutex_unlock(&schedule_lock);
}

static void mutex_init(struct mutex *lock)
{
	assert(!pthread_mutex_init(&lock->value, NULL));
}

static void mutex_lock(struct mutex *lock)
{
	int ret = pthread_mutex_trylock(&lock->value);

	if (!ret)
		return;
	assert(ret == EBUSY);
	if (actor == 2) {
		pthread_mutex_lock(&schedule_lock);
		second_blocked = true;
		pthread_cond_broadcast(&schedule_changed);
		pthread_mutex_unlock(&schedule_lock);
	}
	assert(!pthread_mutex_lock(&lock->value));
}

static void mutex_unlock(struct mutex *lock)
{
	assert(!pthread_mutex_unlock(&lock->value));
}

static void *controlled_memset(void *address, int value, size_t length)
{
	if (scenario == CLEANUP && actor == 1)
		pause_first();
	return memset(address, value, length);
}

static void msm_gem_vma_get(struct drm_gem_object *obj) { obj->refs++; }
static void msm_gem_vma_put(struct drm_gem_object *obj) { obj->refs--; }

static int msm_gem_get_and_pin_iova(struct drm_gem_object *obj,
				  struct drm_gpuvm *vm, uint64_t *iova)
{
	(void)vm;
	if (scenario == PREPARE && actor == 1)
		pause_first();
	if (obj->id == fail_plane)
		return -ENOMEM;
	obj->pins++;
	*iova = 0x1000000 + obj->id * 0x10000;
	return 0;
}

static void msm_gem_unpin_iova(struct drm_gem_object *obj, struct drm_gpuvm *vm)
{
	(void)vm;
	obj->pins--;
}

/* FRAMEBUFFER STRUCT */
#define memset controlled_memset
/* FRAMEBUFFER CALLBACKS */
#undef memset

static struct drm_gpuvm vm;
static struct msm_kms kms = { &vm };
static struct msm_drm_private priv = { &kms };
static struct drm_device device = { &priv };
static struct drm_format_info format = { 1 };
static struct drm_gem_object objects[DRM_FORMAT_MAX_PLANES];
static struct msm_framebuffer fb;

static void setup(void)
{
	fb.base.dev = &device;
	fb.base.format = &format;
	atomic_init(&fb.dirtyfb, 1);
	/* INITIALIZE LOCK */
	for (int i = 0; i < DRM_FORMAT_MAX_PLANES; i++) {
		objects[i].id = i;
		fb.base.obj[i] = &objects[i];
	}
}

static void *first(void *unused)
{
	(void)unused;
	actor = 1;
	if (scenario == CLEANUP)
		msm_framebuffer_cleanup(&fb.base, true);
	else
		assert(!msm_framebuffer_prepare(&fb.base, true));
	return NULL;
}

static void *second(void *unused)
{
	(void)unused;
	actor = 2;
	assert(!msm_framebuffer_prepare(&fb.base, true));
	second_iova = fb.iova[0];
	pthread_mutex_lock(&schedule_lock);
	second_done = true;
	pthread_cond_broadcast(&schedule_changed);
	pthread_mutex_unlock(&schedule_lock);
	return NULL;
}

static int overlap(void)
{
	pthread_t a, b;

	if (scenario == CLEANUP)
		assert(!msm_framebuffer_prepare(&fb.base, true));
	assert(!pthread_create(&a, NULL, first, NULL));
	pthread_mutex_lock(&schedule_lock);
	while (!first_paused)
		pthread_cond_wait(&schedule_changed, &schedule_lock);
	pthread_mutex_unlock(&schedule_lock);
	assert(!pthread_create(&b, NULL, second, NULL));
	pthread_mutex_lock(&schedule_lock);
	while (!second_done && !second_blocked)
		pthread_cond_wait(&schedule_changed, &schedule_lock);
	release_first = true;
	pthread_cond_broadcast(&schedule_changed);
	pthread_mutex_unlock(&schedule_lock);
	assert(!pthread_join(a, NULL));
	assert(!pthread_join(b, NULL));
	if (!fb.iova[0] || !second_iova) {
		fprintf(stderr, "Successful prepare exposed zero IOVA: final=%#llx observed=%#llx\n",
			(unsigned long long)fb.iova[0], (unsigned long long)second_iova);
		return 1;
	}
	assert(objects[0].pins == 1 && objects[0].refs == 1);
	msm_framebuffer_cleanup(&fb.base, true);
	if (scenario == PREPARE)
		msm_framebuffer_cleanup(&fb.base, true);
	assert(!fb.prepare_count && !objects[0].pins && !objects[0].refs);
	assert(fb.dirtyfb == 1);
	return 0;
}

static int pin_failure(void)
{
	format.num_planes = DRM_FORMAT_MAX_PLANES;
	for (int i = 0; i < DRM_FORMAT_MAX_PLANES; i++) {
		fail_plane = i;
		assert(msm_framebuffer_prepare(&fb.base, true) == -ENOMEM);
		for (int j = 0; j < DRM_FORMAT_MAX_PLANES; j++) {
			if (fb.prepare_count || fb.dirtyfb != 1 || fb.iova[j] ||
			    objects[j].pins || objects[j].refs) {
				fprintf(stderr, "Pin failure at plane %d leaked pin state\n", i);
				return 1;
			}
		}
		fail_plane = -1;
		assert(!msm_framebuffer_prepare(&fb.base, true));
		for (int j = 0; j < DRM_FORMAT_MAX_PLANES; j++)
			assert(fb.iova[j] && objects[j].pins == 1 && objects[j].refs == 1);
		msm_framebuffer_cleanup(&fb.base, true);
	}
	return 0;
}

/* WRITEBACK TEST */

int main(int argc, char **argv)
{
	assert(argc == 2);
	setup();
	if (!strcmp(argv[1], "writeback"))
		return writeback_test();
	if (!strcmp(argv[1], "pin-failure"))
		return pin_failure();
	if (!strcmp(argv[1], "cleanup-overlap"))
		scenario = CLEANUP;
	else if (!strcmp(argv[1], "prepare-overlap"))
		scenario = PREPARE;
	else
		return 2;
	return overlap();
}

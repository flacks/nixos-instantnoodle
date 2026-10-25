#include <assert.h>
#include <stdbool.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>

#define __init
#define __exit
struct platform_device;
struct msm_gpu { struct platform_device *pdev; };
struct adreno_gpu { struct msm_gpu base; };
struct a6xx_gpu { struct adreno_gpu base; };
struct device_node { int id; };
struct device { void *data; struct device_node *of_node; const void *match; struct msm_gpu *gpu; bool runtime_enabled; };
struct platform_device { struct device dev; };
struct msm_drm_private { struct platform_device *gpu_pdev; };
struct drm_device { struct msm_drm_private *dev_private; };
struct component_ops {
	int (*bind)(struct device *, struct device *, void *);
	void (*unbind)(struct device *, struct device *, void *);
};
struct of_device_id { const char *compatible; const void *data; };
struct platform_driver {
	int (*probe)(struct platform_device *);
	void (*remove)(struct platform_device *);
	struct { const char *name; const struct of_device_id *of_match_table; } driver;
};
static struct platform_driver adreno_driver;
static bool skip_gpu;
static int warnings, added, removed, add_result, bound, destroyed, bind_result;
static int registered, unregistered;
static struct device *component_device;
static const struct component_ops *component_callbacks;
static struct a6xx_gpu *bound_gpu;
static struct device_node *bound_node;
static bool WARN_ON(bool value) { warnings += value; return value; }
#define WARN_ON_ONCE WARN_ON
static void *dev_get_drvdata(struct device *dev) { return dev->data; }
static void dev_set_drvdata(struct device *dev, void *data) { dev->data = data; }
static const void *of_device_get_match_data(struct device *dev) { return dev->match; }
static inline struct msm_gpu *dev_to_gpu(struct device *dev) { return dev->gpu; }
static inline struct adreno_gpu *to_adreno_gpu(struct msm_gpu *gpu) { return (void *)gpu; }
static inline struct a6xx_gpu *to_a6xx_gpu(struct adreno_gpu *gpu) { return (void *)gpu; }
static int quiesced;
static inline bool pm_runtime_enabled(struct device *dev) { return dev->runtime_enabled; }
static inline int adreno_system_suspend(struct device *dev)
{
	assert(dev->runtime_enabled); dev->runtime_enabled = false; quiesced++; return 0;
}
static int component_add(struct device *dev, const struct component_ops *ops)
{
	added++; component_device = dev; component_callbacks = ops; return add_result;
}
static void component_del(struct device *dev, const struct component_ops *ops)
{
	assert(dev == component_device && ops == component_callbacks); removed++;
}
static int platform_driver_register(struct platform_driver *drv)
{
	assert(drv); registered++; return 0;
}
static void platform_driver_unregister(struct platform_driver *drv)
{
	assert(drv); unregistered++;
}
static int a6xx_gmu_pdev_bind(struct a6xx_gpu *gpu, struct device_node *node)
{
	bound++; bound_gpu = gpu; bound_node = node; return bind_result;
}
static int a6xx_gmu_wrapper_pdev_bind(struct a6xx_gpu *gpu, struct device_node *node)
{
	return a6xx_gmu_pdev_bind(gpu, node);
}
static void a6xx_gmu_destroy(struct a6xx_gpu *gpu)
{
	assert(gpu == bound_gpu);
	assert(!gpu->base.base.pdev->dev.runtime_enabled);
	destroyed++;
}

/* PRODUCTION CALLBACKS */

int main(void)
{
	struct device_node node = {1};
	struct platform_device pdev = { .dev = { .of_node = &node } };
	struct platform_device gpu_pdev = {0};
	struct a6xx_gpu gpu = { .base.base.pdev = &gpu_pdev };
	struct msm_drm_private priv = {0};
	struct drm_device drm = { .dev_private = &priv };
	gpu_pdev.dev.gpu = &gpu.base.base;
	skip_gpu = true;
	adreno_register(); adreno_unregister();
	assert(registered == 0 && unregistered == 0);
	skip_gpu = false;
	adreno_register(); adreno_unregister();
	assert(registered == 2 && unregistered == 2);
	assert(!strcmp(adreno_gmu_driver.driver.name, "adreno_gmu"));
	add_result = -ENOMEM;
	assert(adreno_gmu_driver.probe(&pdev) == -ENOMEM);
	assert(added == 1 && bound == 0);
	add_result = 0;
	assert(adreno_gmu_driver.probe(&pdev) == 0);
	assert(component_device == &pdev.dev && added == 2);
	assert(component_callbacks->bind(&pdev.dev, NULL, &drm) == -ENODEV);
	assert(warnings == 1 && bound == 0);
	priv.gpu_pdev = &gpu_pdev;
	for (int i = 0; i < 3; i++) {
		const struct of_device_id *match = &a6xx_gmu_dt_match[i];
		assert(match->compatible && match->data);
		pdev.dev.match = match->data;
		assert(!pdev.dev.data);
		assert(component_callbacks->bind(&pdev.dev, NULL, &drm) == 0);
		assert(pdev.dev.data == &gpu);
		assert(bound_gpu == &gpu && bound_node == &node);
		gpu_pdev.dev.runtime_enabled = true;
		component_callbacks->unbind(&pdev.dev, NULL, NULL);
		assert(!pdev.dev.data);
	}
	assert(bound == 3 && destroyed == 3 && !a6xx_gmu_dt_match[3].compatible);
	assert(quiesced == 3);
	bind_result = -EPROTO;
	assert(component_callbacks->bind(&pdev.dev, NULL, &drm) == -EPROTO);
	assert(!pdev.dev.data);
	assert(destroyed == 3);
	adreno_gmu_driver.remove(&pdev);
	assert(removed == 1);
	puts("PASS: GMU registration, skipped GPU, three match variants, probe/bind errors and unbind");
	return 0;
}

/* SPDX-License-Identifier: MIT */
#include <drm/msm_drm.h>
#include <fcntl.h>
#include <stdint.h>
#include <string.h>
#include <sys/ioctl.h>

/* Linux MSM UAPI. The image-matched libdrm predates this cache mode. */
#ifndef MSM_BO_CACHED_COHERENT
#define MSM_BO_CACHED_COHERENT 0x080000
#endif

int msm_cached_prime_fd(int dev, uint64_t bytes)
{
	char driver[8] = {0};
	struct drm_version version = {0};
	version.name = driver;
	version.name_len = sizeof(driver);
	if (ioctl(dev, DRM_IOCTL_VERSION, &version) || version.name_len != 3 ||
	    memcmp(driver, "msm", 3))
		return -1;
	struct drm_msm_gem_new gem = {0};
	gem.size = bytes;
	gem.flags = MSM_BO_CACHED_COHERENT;
	if (ioctl(dev, DRM_IOCTL_MSM_GEM_NEW, &gem))
		return -1;
	struct drm_prime_handle prime = {0};
	prime.handle = gem.handle;
	prime.flags = DRM_CLOEXEC | DRM_RDWR;
	int rc = ioctl(dev, DRM_IOCTL_PRIME_HANDLE_TO_FD, &prime);
	struct drm_gem_close release = {0};
	release.handle = gem.handle;
	ioctl(dev, DRM_IOCTL_GEM_CLOSE, &release);
	return rc ? -1 : prime.fd;
}

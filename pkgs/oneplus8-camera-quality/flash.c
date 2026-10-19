/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <linux/v4l2-controls.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <unistd.h>

#include "flash.h"

static int control(int fd, unsigned long request, void *value)
{
	int result;

	do {
		result = ioctl(fd, request, value);
	} while (result < 0 && errno == EINTR);
	return result;
}

static int get(struct camera_flash *flash, unsigned int id, int *value)
{
	struct v4l2_control request = { .id = id };

	if (flash->control(flash->fd, VIDIOC_G_CTRL, &request) < 0)
		return -1;
	*value = request.value;
	return 0;
}

static int set(struct camera_flash *flash, unsigned int id, int value)
{
	struct v4l2_control request = { .id = id, .value = value };

	return flash->control(flash->fd, VIDIOC_S_CTRL, &request);
}

int camera_flash_open(struct camera_flash *flash, const char *device)
{
	struct stat status;
	int mode, source, error;

	*flash = (struct camera_flash) { .fd = -1, .control = control };
	flash->fd = open(device, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (flash->fd < 0)
		return -1;
	if (fstat(flash->fd, &status) < 0)
		goto fail;
	if (!S_ISCHR(status.st_mode)) {
		errno = ENODEV;
		goto fail;
	}
	if (flock(flash->fd, LOCK_EX | LOCK_NB) < 0 ||
	    get(flash, V4L2_CID_FLASH_LED_MODE, &mode) < 0 ||
	    get(flash, V4L2_CID_FLASH_STROBE_SOURCE, &source) < 0 ||
	    get(flash, V4L2_CID_FLASH_INTENSITY, &flash->intensity) < 0 ||
	    get(flash, V4L2_CID_FLASH_TIMEOUT, &flash->timeout) < 0)
		goto fail;
	/* Do not steal an active torch or an externally triggered flash. */
	if (mode != V4L2_FLASH_LED_MODE_NONE || source != V4L2_FLASH_STROBE_SOURCE_SOFTWARE) {
		errno = EBUSY;
		goto fail;
	}
	return 0;
fail:
	error = errno;
	close(flash->fd);
	flash->fd = -1;
	errno = error;
	return -1;
}

static int allowed(struct camera_flash *flash, unsigned int id, int value)
{
	struct v4l2_queryctrl query = { .id = id };

	if (flash->control(flash->fd, VIDIOC_QUERYCTRL, &query) < 0)
		return -1;
	if (query.flags & (V4L2_CTRL_FLAG_DISABLED | V4L2_CTRL_FLAG_READ_ONLY) ||
	    query.step <= 0 || value < query.minimum || value > query.maximum ||
	    (value - query.minimum) % query.step) {
		errno = ERANGE;
		return -1;
	}
	return 0;
}

int camera_flash_prepare(struct camera_flash *flash, int intensity, int timeout)
{
	int error;

	/* Qualification ceiling; do not inherit the driver's 1 A default. */
	if (intensity <= 0 || intensity > 250000 || timeout <= 0 || timeout > 1000000) {
		errno = ERANGE;
		return -1;
	}
	if (allowed(flash, V4L2_CID_FLASH_INTENSITY, intensity) < 0 ||
	    allowed(flash, V4L2_CID_FLASH_TIMEOUT, timeout) < 0)
		return -1;
	if (set(flash, V4L2_CID_FLASH_LED_MODE, V4L2_FLASH_LED_MODE_NONE) < 0 ||
	    set(flash, V4L2_CID_FLASH_STROBE_SOURCE, V4L2_FLASH_STROBE_SOURCE_SOFTWARE) < 0 ||
	    set(flash, V4L2_CID_FLASH_INTENSITY, intensity) < 0 ||
	    set(flash, V4L2_CID_FLASH_TIMEOUT, timeout) < 0 ||
	    set(flash, V4L2_CID_FLASH_LED_MODE, V4L2_FLASH_LED_MODE_FLASH) < 0) {
		error = errno;
		camera_flash_restore(flash);
		errno = error;
		return -1;
	}
	return 0;
}

int camera_flash_start(struct camera_flash *flash)
{
	return set(flash, V4L2_CID_FLASH_STROBE, 1);
}

int camera_flash_stop(struct camera_flash *flash)
{
	int error = 0;

	if (set(flash, V4L2_CID_FLASH_STROBE_STOP, 1) < 0)
		error = errno;
	if (set(flash, V4L2_CID_FLASH_LED_MODE, V4L2_FLASH_LED_MODE_NONE) < 0 && !error)
		error = errno;
	if (error)
		errno = error;
	return error ? -1 : 0;
}

int camera_flash_restore(struct camera_flash *flash)
{
	int error = camera_flash_stop(flash) < 0 ? errno : 0;

	if (set(flash, V4L2_CID_FLASH_INTENSITY, flash->intensity) < 0 && !error)
		error = errno;
	if (set(flash, V4L2_CID_FLASH_TIMEOUT, flash->timeout) < 0 && !error)
		error = errno;
	if (error)
		errno = error;
	return error ? -1 : 0;
}

int camera_flash_close(struct camera_flash *flash)
{
	int result, error;

	if (flash->fd < 0)
		return 0;
	result = camera_flash_restore(flash);
	error = errno;
	if (close(flash->fd) < 0 && !result) {
		result = -1;
		error = errno;
	}
	flash->fd = -1;
	errno = error;
	return result;
}

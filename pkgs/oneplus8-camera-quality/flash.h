/* SPDX-License-Identifier: MIT */
#ifndef CAMERA_FLASH_H
#define CAMERA_FLASH_H

#include <time.h>
#include <linux/videodev2.h>

struct camera_flash {
	int fd;
	int intensity;
	int timeout;
	int (*control)(int fd, unsigned long request, void *value);
};

int camera_flash_open(struct camera_flash *flash, const char *device);
int camera_flash_prepare(struct camera_flash *flash, int intensity, int timeout);
int camera_flash_start(struct camera_flash *flash);
int camera_flash_stop(struct camera_flash *flash);
int camera_flash_restore(struct camera_flash *flash);
int camera_flash_close(struct camera_flash *flash);

#endif

/* SPDX-License-Identifier: MIT */
#include <assert.h>
#include <errno.h>
#include <linux/v4l2-controls.h>
#include <stddef.h>

#include "flash.h"

static unsigned int writes[32];
static int values[32];
static size_t count;
static unsigned int fail;

static int fake_control(int fd, unsigned long request, void *value)
{
	struct v4l2_control *control = value;

	assert(fd == 7);
	if (request == VIDIOC_QUERYCTRL) {
		struct v4l2_queryctrl *query = value;

		query->minimum = 10000;
		query->maximum = 1000000;
		query->step = query->id == V4L2_CID_FLASH_TIMEOUT ? 10000 : 12500;
		if (query->id == V4L2_CID_FLASH_INTENSITY)
			query->minimum = 12500;
		return 0;
	}
	assert(request == VIDIOC_S_CTRL);
	assert(count < sizeof(writes) / sizeof(writes[0]));
	writes[count] = control->id;
	values[count++] = control->value;
	if (control->id == fail) {
		errno = EIO;
		return -1;
	}
	return 0;
}

static struct camera_flash fixture(void)
{
	count = 0;
	fail = 0;
	return (struct camera_flash) {
		.fd = 7,
		.intensity = 1000000,
		.timeout = 1280000,
		.control = fake_control,
	};
}

int main(void)
{
	struct camera_flash flash = fixture();

	/* Configuration never illuminates the LED; only an explicit start does. */
	assert(camera_flash_prepare(&flash, 100000, 500000) == 0);
	for (size_t i = 0; i < count; i++)
		assert(writes[i] != V4L2_CID_FLASH_STROBE);
	assert(camera_flash_start(&flash) == 0);
	assert(writes[count - 1] == V4L2_CID_FLASH_STROBE);
	assert(camera_flash_restore(&flash) == 0);
	assert(writes[count - 4] == V4L2_CID_FLASH_STROBE_STOP);
	assert(writes[count - 3] == V4L2_CID_FLASH_LED_MODE);
	assert(values[count - 3] == V4L2_FLASH_LED_MODE_NONE);
	assert(values[count - 2] == 1000000 && values[count - 1] == 1280000);

	/* Stop failure must still attempt OFF and restore the previous limits. */
	flash = fixture();
	fail = V4L2_CID_FLASH_STROBE_STOP;
	assert(camera_flash_restore(&flash) == -1);
	assert(count == 4 && values[1] == V4L2_FLASH_LED_MODE_NONE);
	assert(values[2] == 1000000 && values[3] == 1280000);

	/* A partially failed preparation must not leave FLASH mode selected. */
	flash = fixture();
	fail = V4L2_CID_FLASH_TIMEOUT;
	assert(camera_flash_prepare(&flash, 100000, 500000) == -1);
	assert(writes[count - 3] == V4L2_CID_FLASH_LED_MODE);
	assert(values[count - 3] == V4L2_FLASH_LED_MODE_NONE);

	/* Reject unsupported steps or unbounded pulses before any device write. */
	flash = fixture();
	assert(camera_flash_prepare(&flash, 100001, 500000) == -1 && count == 0);
	assert(camera_flash_prepare(&flash, 100000, 1280001) == -1 && count == 0);
	return 0;
}

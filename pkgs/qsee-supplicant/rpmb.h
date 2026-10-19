/* SPDX-License-Identifier: BSD-2-Clause */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define QS_RPMB_SERVICE_ID 8192u
#define QS_RPMB_BUFFER_SIZE 25600u
#define QS_RPMB_FRAME_SIZE 512u

struct qs_rpmb {
	int fd;
	uint32_t sectors;
	uint32_t frames_per_transfer;
	bool failed;
};

int qs_rpmb_open(struct qs_rpmb *device, const char *path);
void qs_rpmb_close(struct qs_rpmb *device);
int qs_rpmb_dispatch(struct qs_rpmb *device, void *buffer, size_t size);

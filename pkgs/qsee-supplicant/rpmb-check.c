/* SPDX-License-Identifier: BSD-2-Clause */
#include "rpmb.h"
#include <stdio.h>

int main(int argc, char **argv)
{
	struct qs_rpmb device = { .fd = -1 };
	int ret;

	if (argc != 2) {
		fprintf(stderr, "Usage: %s RPMB_BSG_DEVICE\n", argv[0]);
		return 2;
	}
	ret = qs_rpmb_open(&device, argv[1]);
	if (!ret)
		printf("rpmb_sectors=%u frames_per_transfer=%u counter_transport=1\n",
		       device.sectors, device.frames_per_transfer);
	else
		fprintf(stderr, "RPMB initialization failed: %d\n", ret);
	qs_rpmb_close(&device);
	return ret ? 1 : 0;
}

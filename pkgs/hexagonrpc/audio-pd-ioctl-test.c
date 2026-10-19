/* Validate the daemon's first ioctl without opening a DSP device. */
#include <errno.h>
#include <misc/fastrpc.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

int ioctl(int fd, unsigned long request, ...)
{
	struct fastrpc_init_create_static *init;
	const char *mode = getenv("RPC_TEST_MODE");
	va_list args;

	(void)fd;
	if (!mode)
		_exit(90);
	if (!strcmp(mode, "audio")) {
		if (request != FASTRPC_IOCTL_INIT_CREATE_STATIC)
			_exit(91);
		va_start(args, request);
		init = va_arg(args, struct fastrpc_init_create_static *);
		va_end(args);
		if (!init || init->namelen != 8 || init->memlen != 3145728 ||
		    !init->name || memcmp((void *)(uintptr_t)init->name, "audiopd", 8))
			_exit(92);
	} else if (!strcmp(mode, "sensor")) {
		if (request != FASTRPC_IOCTL_INIT_ATTACH_SNS)
			_exit(93);
	} else if (!strcmp(mode, "root")) {
		if (request != FASTRPC_IOCTL_INIT_ATTACH)
			_exit(94);
	} else {
		_exit(95);
	}

	fputs("FastRPC initialization request verified\n", stderr);
	errno = ENODEV;
	return -1;
}

// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_CREDENTIAL_IO_H
#define ONEPLUS8_CREDENTIAL_IO_H
#include "tee.h"
#include <stdlib.h>
#include <sys/stat.h>

static int read_private(const char *path, uint8_t *data, size_t capacity, size_t *size)
{
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
	struct stat st;
	int ret = 0;
	size_t done = 0;

	if (fd < 0)
		return error("open credential input");
	if (fstat(fd, &st)) {
		ret = error("stat credential input");
		goto out;
	}
	if (!S_ISREG(st.st_mode) || st.st_uid != geteuid() || (st.st_mode & 077) ||
	    st.st_size <= 0 || (uintmax_t)st.st_size > capacity) {
		ret = -EINVAL;
		goto out;
	}
	while (done < (size_t)st.st_size) {
		ssize_t n = read(fd, data + done, st.st_size - done);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0) {
			ret = n < 0 ? error("read credential input") : -EIO;
			goto out;
		}
		done += n;
	}
	uint8_t extra;
	ssize_t n;
	do {
		n = read(fd, &extra, 1);
	} while (n < 0 && errno == EINTR);
	if (n)
		ret = n < 0 ? error("finish credential input") : -EFBIG;
	else
		*size = done;
out:
	if (close(fd) < 0 && !ret)
		ret = error("close credential input");
	return ret;
}

static int number(const char *text, uint64_t *value)
{
	char *end;
	if (!text || *text < '0' || *text > '9')
		return -EINVAL;
	errno = 0;
	*value = strtoull(text, &end, 0);
	return errno || *end ? -EINVAL : 0;
}

#endif

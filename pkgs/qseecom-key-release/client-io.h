/* SPDX-License-Identifier: GPL-2.0-only */
/* The caller owns and locks this 33-byte key buffer. One write is one device
 * transaction; a short write must never become a second unwrap request.
 */
static int qkm_read_key(int fd, const unsigned char *envelope, size_t size,
			unsigned char key[33])
{
	size_t offset = 0;
	ssize_t count;
	int error = EIO;

	explicit_bzero(key, 33);
	do {
		count = write(fd, envelope, size);
	} while (count < 0 && errno == EINTR);
	if (count != (ssize_t)size) {
		if (count < 0)
			error = errno;
		goto fail;
	}
	while (offset < 32) {
		count = read(fd, key + offset, 32 - offset);
		if (count < 0 && errno == EINTR)
			continue;
		if (count <= 0) {
			if (count < 0)
				error = errno;
			goto fail;
		}
		offset += count;
	}
	do {
		count = read(fd, key + 32, 1);
	} while (count < 0 && errno == EINTR);
	if (count != 0) {
		if (count < 0)
			error = errno;
		goto fail;
	}
	return 0;
fail:
	explicit_bzero(key, 33);
	return -error;
}

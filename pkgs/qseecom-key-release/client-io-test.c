#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

static unsigned char expected[33], blob[563];
static size_t position, available, chunk;
static int writes, reads, write_error, read_error;
static bool short_write, write_intr, read_intr;

static ssize_t fake_write(int fd, const void *data, size_t size)
{
	assert(fd == 42 && size == sizeof(blob) && !memcmp(data, blob, size));
	writes++;
	if (write_intr && writes == 1) {
		errno = EINTR;
		return -1;
	}
	if (write_error) {
		errno = write_error;
		return -1;
	}
	return short_write ? 13 : (ssize_t)size;
}

static ssize_t fake_read(int fd, void *data, size_t size)
{
	assert(fd == 42);
	reads++;
	if (read_intr && reads == 1) {
		errno = EINTR;
		return -1;
	}
	if (read_error && reads == 2) {
		errno = read_error;
		return -1;
	}
	if (size > chunk)
		size = chunk;
	if (size > available - position)
		size = available - position;
	memcpy(data, expected + position, size);
	position += size;
	return size;
}

#define write fake_write
#define read fake_read
#include "client-io.h"

int main(void)
{
	unsigned char key[33];
	for (size_t i = 0; i < sizeof(expected); i++)
		expected[i] = i * 7;
	for (int test = 0; test < 9; test++) {
		position = 0; available = 32; chunk = 13;
		writes = reads = write_error = read_error = 0;
		short_write = write_intr = read_intr = false;
		switch (test) {
		case 1: write_intr = true; break;
		case 2: read_intr = true; break;
		case 3: short_write = true; break;
		case 4: write_error = EKEYREJECTED; break;
		case 5: read_error = EIO; break;
		case 6: available = 31; break;
		case 7: available = 33; break;
		case 8: available = 0; break;
		}
		memset(key, 0xaa, sizeof(key));
		int ret = qkm_read_key(42, blob, sizeof(blob), key);
		assert(writes == (test == 1 ? 2 : 1));
		if (test < 3) {
			assert(!ret && !memcmp(key, expected, 32) && !key[32]);
		} else {
			assert(ret < 0);
			for (size_t i = 0; i < sizeof(key); i++)
				assert(!key[i]);
		}
		if (test == 3 || test == 4)
			assert(!reads);
	}
	puts("{\"passed\":true,\"client_io_checks\":9,\"hardware_crypto\":false}");
	return 0;
}

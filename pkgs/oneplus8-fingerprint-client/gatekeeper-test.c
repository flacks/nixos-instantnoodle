// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the real client against fixed legacy packets and failing ioctls. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/tee.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

static int test_open(const char *, int, ...);
static int test_close(int);
static int test_ioctl(int, unsigned long, ...);
static void *test_mmap(void *, size_t, int, int, int, off_t);
static int test_munmap(void *, size_t);
static ssize_t test_read(int, void *, size_t);

#define open test_open
#define close test_close
#define ioctl test_ioctl
#define mmap test_mmap
#define munmap test_munmap
#define read test_read
#define main gatekeeper_main
#include "gatekeeper-credential.c"
#undef main
#undef open
#undef close
#undef read

static struct {
	void *data;
	size_t size;
} buffers[8];
static unsigned allocations, loader_refs, client_refs, commands;
static int fault;
static bool quarantined, enrollment;
static uint8_t secret[32], handle[GK_HANDLE_SIZE];

static int failed(int code)
{
	errno = code;
	return -1;
}

static int test_open(const char *path, int flags, ...)
{
	assert(flags & O_CLOEXEC);
	if (!strcmp(path, "/dev/teepriv0"))
		return 20;
	if (!strcmp(path, "/dev/tee0"))
		return 21;
	if (strstr(path, "/sys/module/"))
		return 50000;
	if (flags & O_CREAT) {
		va_list ap;
		va_start(ap, flags);
		int mode = va_arg(ap, int);
		va_end(ap);
		return open(path, flags, mode);
	}
	return open(path, flags);
}

static int test_close(int fd)
{
	if (fd == 20) {
		loader_refs = 0;
		return 0;
	}
	if (fd == 21) {
		client_refs = 0;
		return 0;
	}
	if (fd == 50000 || (fd > 40 && fd < 48))
		return 0;
	return close(fd);
}

static int test_ioctl(int fd, unsigned long request, ...)
{
	va_list ap;
	va_start(ap, request);
	void *pointer = va_arg(ap, void *);
	va_end(ap);
	if (request == TEE_IOC_VERSION) {
		((struct tee_ioctl_version_data *)pointer)->impl_id = 5;
		return 0;
	}
	if (request == TEE_IOC_SHM_ALLOC) {
		struct tee_ioctl_shm_alloc_data *a = pointer;
		if (fault == 1)
			return failed(ENOMEM);
		assert(++allocations < 8 && a->size == 4096);
		buffers[allocations].size = a->size;
		buffers[allocations].data = malloc(a->size);
		assert(buffers[allocations].data);
		a->id = allocations;
		return 40 + allocations;
	}
	if (request == TEE_IOC_OPEN_SESSION) {
		struct tee_ioctl_buf_data *b = pointer;
		struct tee_ioctl_open_session_arg *a = (void *)(uintptr_t)b->buf_ptr;
		assert(a->num_params == 1 && a->params[0].b == 12);
		assert(!memcmp(buffers[a->params[0].c].data, "keymaster64", 12));
		if (fd == 20) {
			assert(!loader_refs);
			loader_refs++;
			a->session = 11;
		} else {
			assert(fd == 21 && loader_refs == 1);
			if (fault == 2)
				return failed(EIO);
			client_refs++;
			a->session = 22;
		}
		a->ret = 0;
		return 0;
	}
	if (request == TEE_IOC_CLOSE_SESSION) {
		if (fd == 20)
			loader_refs--;
		else {
			assert(fd == 21 && client_refs == 1);
			if (fault == 7)
				return failed(EIO);
			client_refs--;
		}
		return 0;
	}
	assert(request == TEE_IOC_INVOKE && fd == 21);
	struct tee_ioctl_buf_data *b = pointer;
	struct tee_ioctl_invoke_arg *a = (void *)(uintptr_t)b->buf_ptr;
	assert(a->session == 22 && a->num_params == 2);
	assert(!loader_refs && client_refs == 1);
	assert(a->params[0].attr == 5 && a->params[0].a == 0);
	assert(a->params[0].b == (enrollment ? 64 : 122));
	assert(a->params[1].attr == 6 && a->params[1].a == 1024 && a->params[1].b == 128);
	assert(a->params[0].c == a->params[1].c);
	uint8_t *data = buffers[a->params[0].c].data;
	static const uint8_t enroll_header[32] = {
		1,    0x10, 0,	  0, /* Enroll command. */
		0x68, 0x88, 0x1e, 0, /* Linux user 2001000. */
		0,    0,    0,	  0, 0,	 0, 0, 0, /* No old handle. */
		0,    0,    0,	  0, 0,	 0, 0, 0, /* No old password. */
		32,   0,    0,	  0, 32, 0, 0, 0, /* New password offset and size. */
	};
	static const uint8_t verify_header[32] = {
		2,    0x10, 0,	  0, /* Verify command. */
		0x68, 0x88, 0x1e, 0, /* Linux user 2001000. */
		1,    2,    3,	  4, 5,	 6, 7, 8, /* Challenge. */
		32,   0,    0,	  0, 58, 0, 0, 0, /* Handle offset and size. */
		90,   0,    0,	  0, 32, 0, 0, 0, /* Password offset and size. */
	};
	assert(!memcmp(data, enrollment ? enroll_header : verify_header, 32));
	if (!enrollment)
		assert(!memcmp(data + 32, handle, sizeof(handle)));
	assert(!memcmp(data + (enrollment ? 32 : 90), secret, sizeof(secret)));
	for (size_t i = a->params[0].b; i < 1024; i++)
		assert(!data[i]);
	commands++;
	if (fault == 3) {
		quarantined = true;
		return failed(EINTR);
	}
	a->ret = fault == 8 ? UINT32_MAX : 0;
	uint8_t *reply = data + 1024;
	gk_put32(reply, fault == 4 ? (uint32_t)-30 : fault == 9 ? 30000 : 0);
	gk_put32(reply + 4, fault == 5 ? UINT32_MAX : 12);
	gk_put32(reply + 8, fault == 6 ? UINT32_MAX : enrollment ? 58 : 69);
	if (enrollment)
		memcpy(reply + 12, handle, sizeof(handle));
	else {
		uint8_t *token = reply + 12;
		token[0] = fault == 12 ? 1 : 0;
		memcpy(token + 1, data + 8, 8);
		if (fault == 10)
			token[1] ^= 1;
		token[28] = fault == 11 ? 2 : 1;
		memset(token + 37, 0x93, 32);
	}
	return 0;
}

static void *test_mmap(void *p, size_t n, int prot, int flags, int fd, off_t offset)
{
	assert(!p && prot == (PROT_READ | PROT_WRITE) && flags == MAP_SHARED && !offset);
	assert(fd > 40 && fd < 48 && buffers[fd - 40].size == n);
	return buffers[fd - 40].data;
}

static int test_munmap(void *p, size_t n)
{
	for (size_t i = 0; i < n; i++)
		assert(!((uint8_t *)p)[i]);
	free(p);
	return 0;
}

static ssize_t test_read(int fd, void *p, size_t n)
{
	if (fd != 50000)
		return read(fd, p, n);
	assert(n == 4);
	memcpy(p, quarantined ? "Y\n" : "N\n", 2);
	return 2;
}

static void reset(void)
{
	allocations = loader_refs = client_refs = commands = 0;
	quarantined = false;
}

static void fixture(const char *path, const void *data, size_t size)
{
	int fd = open(path, O_WRONLY | O_CREAT | O_EXCL, 0600);
	assert(fd >= 0 && write(fd, data, size) == (ssize_t)size && !close(fd));
}

int main(void)
{
	struct gatekeeper_reply reply;
	memset(secret, 0x57, sizeof(secret));
	memset(handle, 0xa5, sizeof(handle));
	for (unsigned int mode = 0; mode < 2; mode++) {
		enrollment = mode == 0;
		for (fault = 0; fault <= (enrollment ? 9 : 12); fault++) {
			reset();
			int ret = gatekeeper_access(enrollment, 2001000, 0x0807060504030201, secret,
						    sizeof(secret), handle, &reply);
			assert((ret == 0) == (fault == 0));
			assert(!loader_refs && !client_refs && commands <= 1);
			assert(reply.submitted == (commands == 1));
			if (!fault)
				assert(reply.size == (enrollment ? 58 : 69));
			else {
				assert(!reply.size);
				for (unsigned i = 0; i < sizeof(reply.data); i++)
					assert(!reply.data[i]);
			}
			if (fault == 9)
				assert(reply.status == 30000 && commands == 1);
		}
	}
	reset();
	fault = 0;
	assert(gatekeeper_access(true, 999999, 0, secret, sizeof(secret), NULL, &reply) == -EINVAL);
	assert(gatekeeper_access(true, 1000000, 0, secret, sizeof(secret), NULL, &reply) ==
	       -EINVAL);
	assert(gatekeeper_access(true, 3000000, 0, secret, sizeof(secret), NULL, &reply) ==
	       -EINVAL);
	assert(gatekeeper_access(true, 2001000, 0, secret, 65, NULL, &reply) == -EINVAL);
	assert(gatekeeper_access(false, 2001000, 0, secret, 32, NULL, &reply) == -EINVAL);
	assert(!allocations && !commands);
	fixture("test-gk-secret", secret, sizeof(secret));
	char *enroll[] = { "gatekeeper", "enroll", "2001000", "test-gk-secret", "test-gk-handle" };
	enrollment = true;
	assert(!gatekeeper_main(5, enroll) && commands == 1);
	reset();
	assert(gatekeeper_main(5, enroll) == 1 &&
	       !commands); /* Existing handle is never overwritten. */
	char *verify[] = { "gatekeeper",     "verify",	       "2001000",      "0x0807060504030201",
			   "test-gk-secret", "test-gk-handle", "test-gk-token" };
	enrollment = false;
	assert(!gatekeeper_main(7, verify) && commands == 1);
	struct stat st;
	assert(!stat("test-gk-token", &st) && st.st_size == 69 && !(st.st_mode & 077));
	assert(!unlink("test-gk-token"));
	reset();
	fault = 9;
	assert(gatekeeper_main(7, verify) == 1 && commands == 1);
	assert(!stat("test-gk-token", &st) && !st.st_size); /* Uncertain marker survives. */
	reset();
	fault = 0;
	assert(gatekeeper_main(7, verify) == 1 && !commands);
	assert(!unlink("test-gk-token"));
	assert(!chmod("test-gk-secret", 0644));
	assert(gatekeeper_main(7, verify) == 1 && !commands);
	assert(access("test-gk-token", F_OK) == -1);
	assert(!unlink("test-gk-secret") && !unlink("test-gk-handle"));
	puts("Gatekeeper packets, namespace, retry handling, file reservation and cleanup tests "
	     "passed");
	return 0;
}

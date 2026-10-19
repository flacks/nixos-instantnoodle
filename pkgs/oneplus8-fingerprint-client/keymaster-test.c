// SPDX-License-Identifier: GPL-2.0-only
/* Exercise the real client against fixed legacy packets and failing ioctls. */
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/tee.h>
#include <signal.h>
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
static ssize_t test_write(int, const void *, size_t);
static int test_unlink(const char *);

#define open test_open
#define close test_close
#define ioctl test_ioctl
#define mmap test_mmap
#define munmap test_munmap
#define read test_read
#define write test_write
#define unlink test_unlink
#define main keymaster_main
#include "keymaster.c"
#undef main

static struct {
	void *data;
	size_t size;
} buffers[8];
static unsigned allocations, loader_refs, client_refs, commands, created, removed;
static unsigned written, write_calls;
static int fault;
static bool quarantined;
static bool auth_mode, live_operation;
static unsigned auth_fault;
static uint8_t saved[256];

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
		return 10;
	assert(!strcmp(path, "/run/test-envelope"));
	assert(flags == (O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC));
	va_list ap;
	va_start(ap, flags);
	assert(va_arg(ap, int) == 0600);
	va_end(ap);
	if (fault == 8)
		return failed(EEXIST);
	assert(!loader_refs && !client_refs && !quarantined);
	created++;
	return 30;
}

static int test_close(int fd)
{
	if (fd == 20)
		loader_refs = 0;
	if (fd == 21)
		client_refs = 0;
	return 0;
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
		assert(++allocations < 8);
		assert(a->size == (auth_mode && allocations == 3 ? 8192 : 4096));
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
			if (fault == 7 || (auth_mode && auth_fault == 5))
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
	if (auth_mode) {
		uint8_t *data = buffers[a->params[0].c].data;
		uint8_t *response = data + 4096;
		uint32_t command = km_get32(data);

		assert(a->params[0].attr == 5 && a->params[0].a == 0);
		assert(a->params[1].attr == 6 && a->params[1].a == 4096 && a->params[1].b == 4096);
		assert(a->params[0].c == a->params[1].c);
		assert(km_get32(response) == UINT32_MAX);
		commands++;
		if (auth_fault == 2) {
			quarantined = true;
			return failed(EUCLEAN);
		}
		if (auth_fault == 3)
			return 0; /* Unwritten ioctl status is not a completed request. */
		a->ret = 0;
		if (auth_fault == 7)
			a->params[1].b = 1;
		km_put32(response, 0);
		if (command == 0x108) {
			assert(commands == 1 && a->params[0].b == 96);
			km_put32(response + 8, 16);
			km_put32(response + 12, 512);
			km_put32(response + 16, 0x4b4d4b44);
			km_put32(response + 20, 0);
		} else if (command == 0x10f) {
			assert(commands == 2 && a->params[0].b == 560);
			km_put32(response + 8, auth_fault == 4 ? 0 : 0x55667788);
			km_put32(response + 12, auth_fault == 4 ? 0 : 0x11223344);
			live_operation = true;
			if (auth_fault == 6)
				raise(SIGTERM);
		} else if (command == 0x112) {
			assert(commands == 3 && a->params[0].b == 117 && live_operation);
			if (auth_fault == 8)
				return failed(26); /* Transport errno is not Keymaster rejection. */
			assert(km_get32(data + 49) == 0x55667788);
			assert(km_get32(data + 53) == 0x11223344);
			assert(km_get32(data + 57) == 1 && km_get32(data + 61) == 0);
			assert(data[76] == 2 && data[84] == 1);
			for (unsigned i = 85; i < 117; i++)
				assert(data[i] == 0);
			km_put32(response, auth_fault == 1 ? 0 : (uint32_t)-26);
			km_put32(response + 8, 16);
			km_put32(response + 12, 32);
			memset(response + 16, 0x65, 32);
			live_operation = false;
		} else {
			assert(command == 0x113 && a->params[0].b == 12);
			km_put32(response, live_operation ? 0 : (uint32_t)-28);
			live_operation = false;
		}
		return 0;
	}
	assert(a->params[0].attr == 5 && a->params[0].a == 0 && a->params[0].b == 8);
	assert(a->params[1].attr == 6 && a->params[1].a == 64 && a->params[1].b == 256);
	assert(a->params[0].c == a->params[1].c);
	uint8_t *data = buffers[a->params[0].c].data;
	static const uint8_t packet[] = {5, 2, 0, 0, 2, 0, 0, 0};
	assert(!memcmp(data, packet, sizeof(packet)));
	commands++;
	if (fault == 3) {
		quarantined = true;
		return failed(EUCLEAN);
	}
	a->ret = fault == 10 ? UINT32_MAX : 0;
	uint8_t *reply = data + 64;
	km_put32(reply, fault == 4 ? (uint32_t)-38 : 0);
	km_put32(reply + 4, fault == 5 ? UINT32_MAX : 12);
	km_put32(reply + 8, fault == 6 ? 245 : fault == 11 ? 0 : 208);
	memset(reply + 12, 0xa5, 208);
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
	assert(fd == 10 && n == 4);
	memcpy(p, quarantined ? "Y\n" : "N\n", 2);
	return 2;
}

static ssize_t test_write(int fd, const void *p, size_t n)
{
	assert(fd == 30 && n <= sizeof(saved) - written);
	if (++write_calls == 1)
		return failed(EINTR);
	if (fault == 9)
		return failed(ENOSPC);
	if (n > 17)
		n = 17;
	memcpy(saved + written, p, n);
	written += n;
	return n;
}

static int test_unlink(const char *path)
{
	assert(!strcmp(path, "/run/test-envelope") && created == 1);
	removed++;
	return 0;
}

int main(void)
{
	char *lookup[] = {"gatekeeper-client", "lookup"};
	assert(!keymaster_main(2, lookup) && !commands && !created);
	for (fault = 0; fault <= 11; fault++) {
		allocations = loader_refs = client_refs = commands = created = removed = 0;
		written = write_calls = 0;
		quarantined = false;
		memset(saved, 0, sizeof(saved));
		char *args[] = {"gatekeeper-client", "token-key", "/run/test-envelope"};
		int result = keymaster_main(3, args);
		assert((result == 0) == (fault == 0));
		assert(!loader_refs && !client_refs);
		if (!fault) {
			assert(created == 1 && !removed && written == sizeof(saved));
			assert(km_get32(saved + 4) == 12 && km_get32(saved + 8) == 208);
			for (unsigned i = 12; i < 220; i++)
				assert(saved[i] == 0xa5);
			for (unsigned i = 220; i < sizeof(saved); i++)
				assert(!saved[i]);
		} else if (fault == 9)
			assert(created == 1 && removed == 1 && !written);
		else
			assert(!created && !removed && !written);
	}
	auth_mode = true;
	fault = 0;
	for (auth_fault = 0; auth_fault <= 8; auth_fault++) {
		char *args[] = {"gatekeeper-client", "reject-invalid-token"};

		allocations = loader_refs = client_refs = commands = created = removed = 0;
		quarantined = live_operation = false;
		int result = keymaster_main(2, args);
		assert((result == 0) == (auth_fault == 0));
		assert(!loader_refs && !client_refs && !created && !removed);
		if (auth_fault == 0 || auth_fault == 1 || auth_fault == 5)
			assert(commands == 4 && !live_operation);
		if (auth_fault == 2 || auth_fault == 3 || auth_fault == 7)
			assert(commands == 1);
		if (auth_fault == 8)
			assert(commands == 3); /* No replay or abort after uncertain completion. */
		if (auth_fault == 6)
			assert(commands == 3 && !live_operation);
	}
	puts("Resident Keymaster client ABI, invalid-token and cleanup tests passed");
	return 0;
}

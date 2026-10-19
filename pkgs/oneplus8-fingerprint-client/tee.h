// SPDX-License-Identifier: GPL-2.0-only
#ifndef ONEPLUS8_TEE_CLIENT_H
#define ONEPLUS8_TEE_CLIENT_H
#include <errno.h>
#include <fcntl.h>
#include <linux/tee.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

struct session {
	int fd;
	uint32_t id;
	bool opened;
};
struct memory {
	void *data;
	size_t size;
	int id;
};
static int error(const char *operation)
{
	int e = errno;
	fprintf(stderr, "%s: %s\n", operation, strerror(e));
	return -e;
}
static int memory_new(int fd, size_t size, struct memory *memory)
{
	struct tee_ioctl_shm_alloc_data arg = { .size = size };
	int shm = ioctl(fd, TEE_IOC_SHM_ALLOC, &arg);
	if (shm < 0)
		return error("allocate TEE memory");
	void *data = mmap(NULL, arg.size, PROT_READ | PROT_WRITE, MAP_SHARED, shm, 0);
	int saved = errno;
	close(shm);
	if (data == MAP_FAILED) {
		errno = saved;
		return error("map TEE memory");
	}
	*memory = (struct memory){ .data = data, .size = arg.size, .id = arg.id };
	memset(data, 0, arg.size);
	return 0;
}
static void memory_free(struct memory *memory)
{
	if (!memory->data)
		return;
	explicit_bzero(memory->data, memory->size);
	munmap(memory->data, memory->size);
	memory->data = NULL;
}
static int tee_open(bool privileged)
{
	for (unsigned i = 0; i < 16; i++) {
		char path[32];
		struct tee_ioctl_version_data version = {};
		snprintf(path, sizeof(path), privileged ? "/dev/teepriv%u" : "/dev/tee%u", i);
		int fd = open(path, O_RDWR | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (!ioctl(fd, TEE_IOC_VERSION, &version) && version.impl_id == 5)
			return fd;
		close(fd);
	}
	errno = ENODEV;
	return error("open QSEECOM TEE");
}
static int session_open(struct session *s, bool privileged, const char *app_name)
{
	struct memory name = {};
	uint64_t storage[(sizeof(struct tee_ioctl_open_session_arg) +
			  sizeof(struct tee_ioctl_param) + 7) /
			 8] = {};
	struct tee_ioctl_open_session_arg *arg = (void *)storage;
	struct tee_ioctl_buf_data buf = { .buf_ptr = (uintptr_t)storage,
					  .buf_len = sizeof(storage) };
	int ret;
	s->fd = tee_open(privileged);
	if (s->fd < 0)
		return s->fd;
	ret = memory_new(s->fd, 4096, &name);
	if (ret)
		return ret;
	size_t length = strlen(app_name) + 1;
	if (length > 64) {
		memory_free(&name);
		return -EINVAL;
	}
	memcpy(name.data, app_name, length);
	arg->num_params = 1;
	arg->ret = UINT32_MAX;
	arg->params[0] = (struct tee_ioctl_param){ .attr = TEE_IOCTL_PARAM_ATTR_TYPE_MEMREF_INPUT,
						   .b = length,
						   .c = name.id };
	ret = ioctl(s->fd, TEE_IOC_OPEN_SESSION, &buf);
	if (ret < 0)
		ret = error("open trusted-app session");
	else {
		s->id = arg->session;
		s->opened = true; /* even malformed metadata must not lose the session */
		if (arg->ret || !arg->session)
			ret = -EPROTO;
	}
	memory_free(&name);
	return ret;
}
static int session_close(struct session *s)
{
	int ret = 0;
	if (s->opened) {
		struct tee_ioctl_close_session_arg arg = { .session = s->id };
		if (ioctl(s->fd, TEE_IOC_CLOSE_SESSION, &arg) < 0)
			ret = error("close trusted-app session");
		s->opened = false;
	}
	if (s->fd >= 0) {
		close(s->fd);
		s->fd = -1;
	}
	return ret;
}
static int healthy_transport(void)
{
	const char *paths[] = {
		"/sys/module/qseecom_checked_tee/parameters/recovery_required",
		"/sys/module/qcom_scm/parameters/qseecom_recovery_required",
	};
	for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
		int fd = open(paths[i], O_RDONLY | O_CLOEXEC);
		char value[4] = {};
		if (fd < 0)
			return error("read transport state");
		ssize_t n = read(fd, value, sizeof(value));
		close(fd);
		if (n != 2 || memcmp(value, "N\n", 2))
			return -EHOSTDOWN;
	}
	return 0;
}
#endif

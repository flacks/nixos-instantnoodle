/* SPDX-License-Identifier: BSD-2-Clause */
#include "rpmb.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <linux/bsg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

enum { RPMB_INIT = 0x101, RPMB_READ, RPMB_WRITE, RPMB_PARTITIONS };
enum { COUNTER = 2, WRITE_DATA = 3, READ_DATA = 4, READ_RESULT = 5 };
enum { FRAME = QS_RPMB_FRAME_SIZE, HEADER = 24, RESPONSE = 20 };

static int check_counter(struct qs_rpmb *device);

static uint32_t get32(const unsigned char *p)
{
	return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(unsigned char *p, uint32_t value)
{
	for (unsigned int i = 0; i < 4; i++)
		p[i] = value >> (i * 8);
}

static unsigned int be16(const unsigned char *p)
{
	return (unsigned int)p[0] << 8 | p[1];
}

static int read_number(const char *directory, const char *name, uint64_t *value)
{
	char path[PATH_MAX], text[40], *end;
	int length = snprintf(path, sizeof(path), "%s/%s", directory, name);
	int fd, saved;
	ssize_t size;

	if (length < 0 || (size_t)length >= sizeof(path))
		return -ENAMETOOLONG;
	fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -errno;
	size = read(fd, text, sizeof(text) - 1);
	saved = errno;
	close(fd);
	if (size < 0)
		return -saved;
	if (!size || (size_t)size == sizeof(text) - 1 || text[0] < '0' || text[0] > '9')
		return -EINVAL;
	text[size] = 0;
	errno = 0;
	*value = strtoull(text, &end, 0);
	if (errno || end == text || (*end && strcmp(end, "\n")))
		return -EINVAL;
	return 0;
}

int qs_rpmb_open(struct qs_rpmb *device, const char *path)
{
	char link[PATH_MAX], node[PATH_MAX], controller[PATH_MAX];
	struct stat st;
	uint64_t type, enabled, block_shift, blocks, frames;
	char *slash;
	int ret, fd;

	if (!device || !path || !*path)
		return -EINVAL;
	if (device->fd >= 0)
		return -EBUSY;
	fd = open(path, O_RDWR | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -errno;
	if (fstat(fd, &st)) {
		ret = -errno;
		goto fail;
	}
	if (!S_ISCHR(st.st_mode)) {
		ret = -ENODEV;
		goto fail;
	}
	if (flock(fd, LOCK_EX | LOCK_NB)) {
		ret = -errno;
		goto fail;
	}
	/* Resolve the opened character device, not a guessed SCSI or host number. */
	snprintf(link, sizeof(link), "/sys/dev/char/%u:%u", major(st.st_rdev), minor(st.st_rdev));
	if (!realpath(link, node)) {
		ret = -errno;
		goto fail;
	}
	/* BSG class nodes live beneath the actual SCSI device's bsg directory. */
	if (!(slash = strrchr(node, '/')) || strncmp(slash + 1, "ufs-bsg", 7) == 0) {
		ret = -ENODEV;
		goto fail;
	}
	*slash = 0;
	if (!(slash = strrchr(node, '/')) || strcmp(slash, "/bsg")) {
		ret = -ENODEV;
		goto fail;
	}
	*slash = 0;
	slash = strrchr(node, ':');
	if (!slash || strcmp(slash, ":49476")) {
		ret = -ENODEV;
		goto fail;
	}
	ret = read_number(node, "type", &type);
	if (ret || type != 30) {
		ret = ret ? ret : -ENODEV;
		goto fail;
	}
	ret = read_number(node, "unit_descriptor/lu_enable", &enabled);
	if (ret || enabled != 1) {
		ret = ret ? ret : -ENODEV;
		goto fail;
	}
	ret = read_number(node, "unit_descriptor/logical_block_size", &block_shift);
	if (ret || block_shift != 8) {
		ret = ret ? ret : -EOPNOTSUPP;
		goto fail;
	}
	ret = read_number(node, "unit_descriptor/logical_block_count", &blocks);
	if (ret || !blocks || blocks > 65536 || (blocks & 1)) {
		ret = ret ? ret : -EOPNOTSUPP;
		goto fail;
	}
	memcpy(controller, node, strlen(node) + 1);
	for (;;) {
		ret = read_number(controller, "geometry_descriptor/rpmb_rw_size", &frames);
		if (ret != -ENOENT)
			break;
		slash = strrchr(controller, '/');
		if (!slash || slash == controller)
			break;
		*slash = 0;
	}
	if (ret || !frames || frames > 255) {
		ret = ret ? ret : -EINVAL;
		goto fail;
	}
	/* TZ reports 512-byte sectors; RPMB data addresses use 256-byte blocks. */
	*device =
		(struct qs_rpmb){ .fd = fd, .sectors = blocks / 2, .frames_per_transfer = frames };
	ret = check_counter(device);
	if (ret) {
		qs_rpmb_close(device);
		return ret;
	}
	return 0;
fail:
	close(fd);
	return ret;
}

void qs_rpmb_close(struct qs_rpmb *device)
{
	if (!device)
		return;
	if (device->fd >= 0)
		close(device->fd);
	*device = (struct qs_rpmb){ .fd = -1 };
}

static int scsi(struct qs_rpmb *device, bool output, unsigned char *data, size_t size,
		bool startup_counter)
{
	unsigned char cdb[12] = { output ? 0xb5 : 0xa2, 0xec, 0, 1 };
	unsigned char sense[64] = {};
	struct sg_io_v4 io = {
		.guard = 'Q',
		.request_len = sizeof(cdb),
		.request = (uintptr_t)cdb,
		.max_response_len = sizeof(sense),
		.response = (uintptr_t)sense,
		.timeout = 3000,
	};
	int ret;

	if (!size || size % FRAME || size > QS_RPMB_BUFFER_SIZE)
		return -EINVAL;
	for (unsigned int i = 0; i < 4; i++)
		cdb[9 - i] = size >> (8 * i);
	if (output) {
		io.dout_xfer_len = size;
		io.dout_xferp = (uintptr_t)data;
	} else {
		io.din_xfer_len = size;
		io.din_xferp = (uintptr_t)data;
	}
	ret = ioctl(device->fd, 0x2285, &io);
	if (!ret && startup_counter && output && size == FRAME && be16(data + 510) == COUNTER &&
	    !io.transport_status && io.device_status == 2 && io.driver_status == 8 &&
	    io.response_len >= 14 && io.response_len <= sizeof(sense) &&
	    (sense[0] & 0x7f) == 0x70 && (sense[2] & 0xf) == 6 && sense[12] == 0x29 &&
	    sense[13] == 0)
		return -EAGAIN; /* Counter-only startup probe may clear power-on Unit Attention. */
	if (ret || io.driver_status || io.transport_status || io.device_status || io.din_resid ||
	    io.dout_resid || io.response_len > sizeof(sense) || (io.info & 1)) {
		ret = ret < 0 ? -errno : -EIO;
		fprintf(stderr,
			"event=rpmb_transport_error errno=%d driver=%u transport=%u device=%u\n",
			-ret, io.driver_status, io.transport_status, io.device_status);
		/* Never replay a write after an ambiguous completion. */
		device->failed = true;
		return ret;
	}
	return 0;
}

static int check_counter(struct qs_rpmb *device)
{
	unsigned char request[FRAME] = {}, reply[FRAME] = {};
	int ret;

	if (getrandom(request + 484, 16, GRND_NONBLOCK) != 16)
		return -EIO;
	request[511] = COUNTER;
	ret = scsi(device, true, request, sizeof(request), true);
	if (ret == -EAGAIN)
		ret = scsi(device, true, request, sizeof(request), false);
	if (!ret)
		ret = scsi(device, false, reply, sizeof(reply), false);
	if (!ret && (be16(reply + 510) != COUNTER << 8 || be16(reply + 508) ||
		     memcmp(reply + 484, request + 484, 16)))
		ret = -EPROTO;
	explicit_bzero(request, sizeof(request));
	explicit_bzero(reply, sizeof(reply));
	return ret;
}

static bool range_valid(const struct qs_rpmb *device, const unsigned char *frame,
			unsigned int blocks)
{
	unsigned int start = be16(frame + 504);
	return blocks && start < device->sectors * 2 && blocks <= device->sectors * 2 - start;
}

static int validate_frames(const struct qs_rpmb *device, const unsigned char *request,
			   uint32_t command, uint32_t total, uint32_t input_frames, uint32_t batch)
{
	unsigned int remaining = total;

	for (unsigned int i = 0; i < input_frames; i++) {
		const unsigned char *frame = request + i * FRAME;
		unsigned int kind = be16(frame + 510), count = be16(frame + 506);
		unsigned int transfer = remaining < batch ? remaining : batch;

		if (command == RPMB_READ) {
			if (kind == COUNTER) {
				if (total != 1 || count || be16(frame + 504))
					return -EINVAL;
			} else if (kind != READ_DATA || (count && count != transfer) ||
				   !range_valid(device, frame, transfer)) {
				return -EINVAL;
			}
			remaining -= transfer;
		} else {
			const unsigned char *first = request + (i / batch) * batch * FRAME;

			/* A batch is one authenticated transaction; preserve its signed bytes. */
			if (kind != WRITE_DATA || count != batch ||
			    !range_valid(device, frame, batch) ||
			    memcmp(frame + 500, first + 500, 6))
				return -EINVAL;
		}
	}
	return 0;
}

int qs_rpmb_dispatch(struct qs_rpmb *device, void *buffer, size_t size)
{
	unsigned char *p = buffer, *request = NULL, *reply = NULL;
	uint32_t command, version, total, length, offset, batch, input_frames, reply_frames;
	size_t request_size = 0, reply_size = 0;
	int ret = 0;

	if (!device || !buffer || device->fd < 0 || device->failed || size < 40)
		return -1;
	if (size > QS_RPMB_BUFFER_SIZE)
		size = QS_RPMB_BUFFER_SIZE;
	command = get32(p);
	if (command == RPMB_INIT) {
		version = get32(p + 4);
		memset(p, 0, 40);
		put32(p, command);
		/* Stock rejects v0 as v1, and negotiates later versions down to v2. */
		put32(p + 4, version > 1 ? 2 : 1);
		if (!version) {
			put32(p + 8, -1);
			return 0;
		}
		put32(p + 12, device->sectors);
		put32(p + 16, device->frames_per_transfer);
		if (version > 1)
			put32(p + 20, 9); /* UFS_RPMB, installed v2 40-byte response. */
		fprintf(stderr, "event=rpmb_init version=%u sectors=%u frames=%u\n", version,
			device->sectors, device->frames_per_transfer);
		return 0;
	}
	if (command == RPMB_PARTITIONS) {
		fprintf(stderr, "event=rpmb_partitions version=%u device=%u configured=0\n",
			get32(p + 4), get32(p + 8));
		/* No external partition configuration. Match stock's absent-file response. */
		memset(p, 0, 16);
		put32(p, command);
		put32(p + 4, -1);
		put32(p + 12, 16);
		return 0;
	}
	version = get32(p + 16);
	if (command != RPMB_READ && command != RPMB_WRITE) {
		ret = -EOPNOTSUPP;
		goto respond;
	}
	total = get32(p + 4);
	length = get32(p + 8);
	offset = get32(p + 12);
	batch = command == RPMB_READ ? device->frames_per_transfer : get32(p + 20);
	if (!batch || batch > device->frames_per_transfer || !total ||
	    total > (size - RESPONSE) / FRAME ||
	    offset < (command == RPMB_READ ? RESPONSE : HEADER) || offset > size ||
	    (command == RPMB_WRITE && total % batch)) {
		ret = -EINVAL;
		goto respond;
	}
	input_frames = command == RPMB_READ ? (total + batch - 1) / batch : total;
	request_size = input_frames * FRAME;
	reply_frames = command == RPMB_READ ? total : 1;
	reply_size = reply_frames * FRAME;
	if (length != request_size || request_size > size - offset) {
		ret = -EINVAL;
		goto respond;
	}
	ret = validate_frames(device, p + offset, command, total, input_frames, batch);
	if (ret)
		goto respond;
	/* Requests and response frames can overlap, including the write batch field. */
	request = malloc(request_size);
	reply = calloc(1, reply_size);
	if (!request || !reply) {
		ret = -ENOMEM;
		goto respond;
	}
	memcpy(request, p + offset, request_size);
	for (unsigned int i = 0, remaining = total; remaining; i++) {
		unsigned int count = remaining < batch ? remaining : batch;
		unsigned char *in = request + (command == RPMB_READ ? i : i * batch) * FRAME;
		unsigned char *out = reply + (command == RPMB_READ ? i * batch : 0) * FRAME;
		unsigned int kind = command == RPMB_READ ? be16(in + 510) : WRITE_DATA;

		ret = scsi(device, true, in, command == RPMB_READ ? FRAME : count * FRAME, false);
		if (ret)
			break;
		if (command == RPMB_WRITE) {
			unsigned char result[FRAME] = {};

			result[511] = READ_RESULT;
			ret = scsi(device, true, result, sizeof(result), false);
			if (ret)
				break;
		}
		ret = scsi(device, false, out, command == RPMB_READ ? count * FRAME : FRAME, false);
		if (ret)
			break;
		unsigned char *last = out + (command == RPMB_READ ? count - 1 : 0) * FRAME;

		if (be16(last + 510) != kind << 8 || (!be16(last + 508) && command == RPMB_READ &&
						      memcmp(last + 484, in + 484, 16))) {
			device->failed = true;
			ret = -EPROTO;
			break;
		}
		/* Return genuine device failures to TZ, without issuing further writes. */
		if (be16(last + 508)) {
			if (command == RPMB_READ)
				reply_size = (i * batch + count) * FRAME;
			break;
		}
		remaining -= count;
	}
respond:
	memset(p, 0, size);
	put32(p, command);
	put32(p + 4, ret);
	put32(p + 12, RESPONSE);
	put32(p + 16, version);
	if (!ret) {
		memcpy(p + RESPONSE, reply, reply_size);
		put32(p + 8, reply_size);
	}
	if (request) {
		explicit_bzero(request, request_size);
		free(request);
	}
	if (reply) {
		explicit_bzero(reply, reply_size);
		free(reply);
	}
	fprintf(stderr, "event=rpmb_transfer command=%u status=%d bytes=%zu failed=%u\n", command,
		ret, ret ? 0 : reply_size, device->failed);
	/* An uncertain hardware exchange fails the listener callback as well. */
	return device->failed ? -1 : 0;
}

/* SPDX-License-Identifier: GPL-3.0-or-later */
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "aee_error.h"
#include "apps_std.h"
#include "hexagonfs.h"
#include "listener.h"
#include "rpcd_builder.h"

#define CHECK(condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "File-position check failed at line %d\n", __LINE__); \
		return 1; \
	} \
} while (0)

static uint32_t position(struct fastrpc_interface *iface, uint32_t fd,
			 int32_t *pos)
{
	struct fastrpc_io_buffer in = { .p = &fd, .s = sizeof(fd) };
	struct fastrpc_io_buffer out = { .p = pos, .s = sizeof(*pos) };

	return iface->procs[8].impl(iface->data, &in, &out);
}

static uint32_t seek_file(struct fastrpc_interface *iface, uint32_t fd,
			 int32_t off, uint32_t whence)
{
	uint32_t args[] = { fd, (uint32_t)off, whence };
	struct fastrpc_io_buffer in = { .p = args, .s = sizeof(args) };

	return iface->procs[9].impl(iface->data, &in, NULL);
}

int main(int argc, char **argv)
{
	const struct fastrpc_function_def_interp2 *def;
	struct fastrpc_interface *iface;
	struct hexagonfs_dirent *root;
	char env[] = "ADSP_AVS_CFG_PATH", delim[] = ";", name[] = "sample", mode[] = "r";
	uint32_t lengths[] = { sizeof(env), sizeof(delim), sizeof(name), sizeof(mode) };
	uint32_t fd = UINT32_MAX, read_args[2], read_result[2];
	int32_t pos = -1;
	char data[512];
	struct fastrpc_io_buffer open_in[] = {
		{ .p = lengths, .s = sizeof(lengths) },
		{ .p = env, .s = sizeof(env) },
		{ .p = delim, .s = sizeof(delim) },
		{ .p = name, .s = sizeof(name) },
		{ .p = mode, .s = sizeof(mode) },
	};
	struct fastrpc_io_buffer open_out = { .p = &fd, .s = sizeof(fd) };
	struct fastrpc_io_buffer read_in = { .p = read_args, .s = sizeof(read_args) };
	struct fastrpc_io_buffer read_out[] = {
		{ .p = read_result, .s = sizeof(read_result) },
		{ .p = data, .s = sizeof(data) },
	};

	CHECK(argc == 2);
	root = construct_root_dir(argv[1], "adsp");
	CHECK(root != NULL);
	iface = fastrpc_apps_std_init(root);
	CHECK(iface != NULL);
	/* The captured scalar 0x08010100 is method 8, one input and one output. */
	if (!iface->procs[8].def || !iface->procs[8].impl) {
		fprintf(stderr, "Missing apps_std method 8 (ftell)\n");
		return 98;
	}
	def = iface->procs[8].def;
	CHECK(def->msg_id == 8 && def->in_nums == 1 && def->in_bufs == 0);
	CHECK(def->out_nums == 1 && def->out_bufs == 0);
	CHECK(iface->procs[19].impl(iface->data, open_in, &open_out) == 0);
	CHECK(position(iface, fd, &pos) == 0 && pos == 0);
	read_args[0] = fd;
	read_args[1] = sizeof(data);
	CHECK(iface->procs[4].impl(iface->data, &read_in, read_out) == 0);
	CHECK(read_result[0] == 512 && read_result[1] == 0);
	CHECK(position(iface, fd, &pos) == 0 && pos == 512);
	CHECK(position(iface, fd, &pos) == 0 && pos == 512);
	CHECK(seek_file(iface, fd, -16, 1) == 0);
	CHECK(position(iface, fd, &pos) == 0 && pos == 496);
	CHECK(seek_file(iface, fd, -8, 2) == 0);
	CHECK(position(iface, fd, &pos) == 0 && pos == 1276);
	CHECK(seek_file(iface, fd, 0, 3) == AEE_EBADPARM);
	CHECK(seek_file(iface, fd, 0, UINT32_MAX) == AEE_EBADPARM);
	CHECK(position(iface, fd, &pos) == 0 && pos == 1276);
	CHECK(seek_file(iface, fd, -1, 0) != 0);
	CHECK(seek_file(iface, fd, INT32_MAX, 0) == 0);
	CHECK(position(iface, fd, &pos) == 0 && pos == INT32_MAX);
	CHECK(seek_file(iface, fd, 1, 1) == 0);
	CHECK(position(iface, fd, &pos) != 0 && pos == 0);
	CHECK(seek_file(iface, fd, 0, 0) == 0);
	CHECK(position(iface, UINT32_MAX, &pos) != 0 && pos == 0);
	CHECK(position(iface, HEXAGONFS_MAX_FD, &pos) != 0 && pos == 0);
	/* Root is a virtual directory, with no file-position operation. */
	CHECK(position(iface, 0, &pos) != 0 && pos == 0);
	CHECK(iface->procs[3].impl(iface->data, &open_out, NULL) == 0);
	CHECK(position(iface, fd, &pos) != 0 && pos == 0);
	/* The existing filesystem requires children to close before parents. */
	fd = 2;
	CHECK(iface->procs[3].impl(iface->data, &open_out, NULL) == 0);
	fd = 1;
	CHECK(iface->procs[3].impl(iface->data, &open_out, NULL) == 0);
	fastrpc_apps_std_deinit(iface);
	puts("File-position protocol checks passed");
	return 0;
}

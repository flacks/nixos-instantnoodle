/* Exercise the actual client and ioctl packets with simulated TEE responses. */
#include "control.h"
#include <assert.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/tee.h>
#include <poll.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/random.h>
#include <unistd.h>
static int test_open(const char *, int, ...);
static int test_close(int);
static int test_ioctl(int, unsigned long, ...);
static void *test_mmap(void *, size_t, int, int, int, off_t);
static int test_munmap(void *, size_t);
static ssize_t test_read(int, void *, size_t);
static ssize_t test_write(int, const void *, size_t);
static int test_fstat(int, struct stat *);
static int test_clock(clockid_t, struct timespec *);
static int test_poll(struct pollfd *, nfds_t, int);
#define fstat test_fstat
#define open test_open
#define close test_close
#define ioctl test_ioctl
#define mmap test_mmap
#define munmap test_munmap
#define read test_read
#define write test_write
#define clock_gettime test_clock
#define poll test_poll
#define main client_main
#include "client.c"
#undef main

static struct {
	void *data;
	size_t size;
} buffers[16];
static unsigned allocations, load_refs, client_refs, sends, stops, starts;
static int fault;
static bool quarantine, board_open, power, quality_run, key_run, illuminated;
static unsigned key_loader_refs, key_client_refs, key_sends;
static unsigned light_requests, light_releases;
static bool enrollment_run, sample_run;
static bool inventory_run;
static bool deletion_run;
static unsigned deletions;
static bool match_run, verify_run;
static unsigned auth_loader_refs, auth_client_refs, auth_commands, auth_begins;
static bool auth_live;
static const char *proof_name = "valid";
static bool session_run;
static unsigned session_samples, session_saves, session_cancels, session_posts, frame_stage;
static const char *session_input = "sample\nsample\nsave\n";
static size_t input_position;
static unsigned credential_reads[2], credential_sends;
static int fail(void)
{
	errno = EIO;
	return -1;
}
static int test_open(const char *path, int flags, ...)
{
	assert(flags & O_CLOEXEC);
	if (!strcmp(path, "/sys/kernel/debug/ae94000.dsi.0/fingerprint_hbm"))
		return 11;
	if (strstr(path, "/sys/module/"))
		return 10;
	if (match_run && !power && !strcmp(path, "/dev/teepriv0"))
		return 36;
	if (match_run && !power && !strcmp(path, "/dev/tee0"))
		return 37;
	if (!strcmp(path, "/dev/teepriv0"))
		return (((key_run || inventory_run || deletion_run || match_run) && sends == 5) ||
			(enrollment_run && (sends == 5 || sends == 8)))
			   ? 32
			   : 20;
	if (!strcmp(path, "/dev/tee0"))
		return (((key_run || inventory_run || deletion_run || match_run) && sends == 5) ||
			(enrollment_run && (sends == 5 || sends == 8)))
			   ? 33
			   : 21;
	if (!strcmp(path, "/run/test-gk-secret"))
		return 34;
	if (!strcmp(path, "/run/test-gk-handle"))
		return 35;
	if (!strcmp(path, "/dev/oneplus8-fingerprint-power")) {
		assert(!board_open);
		board_open = true;
		return 30;
	}
	errno = ENOENT;
	return -1;
}
static int test_close(int fd)
{
	if (fd == 36)
		auth_loader_refs = 0;
	if (fd == 37)
		auth_client_refs = 0;
	if (fd == 20)
		load_refs = 0;
	if (fd == 21)
		client_refs = 0;
	if (fd == 30)
		board_open = false;
	if (fd == 32)
		key_loader_refs = 0;
	if (fd == 33)
		key_client_refs = 0;
	return 0;
}
static int test_ioctl(int fd, unsigned long request, ...)
{
	if (request == ONEPLUS8_FP_POWER_ON) {
		assert(fd == 30 && !load_refs && !client_refs);
		starts++;
		if (fault == 1)
			return fail();
		power = true;
		return 0;
	}
	if (request == ONEPLUS8_FP_POWER_OFF) {
		assert(fd == 30 && !load_refs && !client_refs && !quarantine);
		stops++;
		power = false;
		return 0;
	}
	va_list ap;
	va_start(ap, request);
	void *ptr = va_arg(ap, void *);
	va_end(ap);
	if (request == TEE_IOC_VERSION) {
		((struct tee_ioctl_version_data *)ptr)->impl_id = 5;
		return 0;
	}
	if (request == TEE_IOC_SHM_ALLOC) {
		struct tee_ioctl_shm_alloc_data *a = ptr;
		if (fault == 4 && a->size > 4096)
			return fail();
		assert(++allocations < 16);
		buffers[allocations].data = malloc(a->size);
		assert(buffers[allocations].data);
		buffers[allocations].size = a->size;
		a->id = allocations;
		return 40 + allocations;
	}
	if (request == TEE_IOC_OPEN_SESSION) {
		struct tee_ioctl_buf_data *buf = ptr;
		struct tee_ioctl_open_session_arg *a = (void *)(uintptr_t)buf->buf_ptr;
		assert(a->num_params == 1);
		if (fd == 36 || fd == 37) {
			assert(match_run && !power && a->params[0].b == 12);
			assert(!memcmp(buffers[a->params[0].c].data, "keymaster64", 12));
			if (fd == 36) {
				auth_loader_refs++;
				a->session = 41;
			} else {
				assert(auth_loader_refs == 1);
				auth_client_refs++;
				a->session = 42;
			}
			a->ret = 0;
			return 0;
		}
		if (fd == 32 || fd == 33) {
			assert(a->params[0].b == 12 && power && client_refs == 1);
			assert(!memcmp(buffers[a->params[0].c].data, "keymaster64", 12));
			if (fd == 32) {
				key_loader_refs++;
				a->session = 31;
			} else {
				if (fault == 50)
					return fail();
				key_client_refs++;
				a->session = 32;
			}
			a->ret = 0;
			return 0;
		}
		assert(a->params[0].b == 8);
		assert(!memcmp(buffers[a->params[0].c].data, "gfp9608", 8));
		if (fd == 20) {
			assert(power && !load_refs);
			if (fault == 2)
				return fail();
			load_refs++;
			a->session = 11;
		} else {
			assert(fd == 21 && load_refs == 1);
			if (fault == 3)
				return fail();
			client_refs++;
			a->session = 22;
		}
		a->ret = 0;
		return 0;
	}
	if (request == TEE_IOC_CLOSE_SESSION) {
		struct tee_ioctl_close_session_arg *a = ptr;
		if (fd == 36 || fd == 37) {
			if (fd == 36) {
				assert(a->session == 41 && auth_loader_refs == 1);
				auth_loader_refs--;
			} else {
				assert(a->session == 42 && auth_client_refs == 1);
				if (fault == 206)
					return fail();
				auth_client_refs--;
			}
			return 0;
		}
		if (fd == 32 || fd == 33) {
			assert(client_refs == 1 && power);
			if (fd == 32) {
				assert(a->session == 31 && key_loader_refs == 1);
				key_loader_refs--;
			} else {
				assert(a->session == 32 && key_client_refs == 1);
				key_client_refs--;
			}
			return 0;
		}
		if (fd == 20) {
			assert(a->session == 11 && load_refs);
			load_refs--;
		} else {
			assert(fd == 21 && a->session == 22 && client_refs);
			client_refs--;
		}
		if (fault == 5 || (fault == 179 && fd == 21))
			return fail();
		return 0;
	}
	if (request == TEE_IOC_INVOKE && fd == 37) {
		struct tee_ioctl_buf_data *b = ptr;
		struct tee_ioctl_invoke_arg *a = (void *)(uintptr_t)b->buf_ptr;
		uint8_t *p = buffers[a->params[0].c].data, *r = p + 4096;
		uint32_t c = g5_get32(p);
		assert(a->session == 42 && a->num_params == 2 && auth_client_refs == 1);
		assert(!auth_loader_refs && a->params[1].a == 4096 && a->params[1].b == 4096);
		auth_commands++;
		a->ret = 0;
		g5_put32(r, 0);
		if (c == 0x108) {
			assert(g5_get64(p + 76) == UINT64_C(0x0102030405060708));
			g5_put32(r, fault == 200 ? (uint32_t)-49 : 0);
			g5_put32(r + 8, 16);
			g5_put32(r + 12, 512);
			g5_put64(r + 16, UINT64_C(0x4b4d4b44));
		} else if (c == 0x10f) {
			auth_begins++;
			g5_put32(r, fault == 201 ? (uint32_t)-38 : 0);
			g5_put64(r + 8, UINT64_C(0x1122334455667787) + auth_begins);
			auth_live = fault != 201;
			if (fault == 208)
				raise(SIGTERM);
		} else if (c == 0x112) {
			assert(auth_live && sends == 14 && !illuminated);
			if (fault == 204) {
				errno = 26;
				return -1;
			}
			uint8_t *token = p + 48;
			assert(g5_get64(token + 1) == UINT64_C(0x1122334455667788));
			assert(g5_get64(token + 9) ==
			       (UINT64_C(0x0102030405060708) ^ !strcmp(proof_name, "identity")));
			assert(token[37] == (0x93 ^ !strcmp(proof_name, "mac")));
			bool valid = !strcmp(proof_name, "valid");
			g5_put32(r, fault == 202 ? 0 : fault == 203 || !valid ? (uint32_t)-26 : 0);
			g5_put32(r + 8, 16);
			g5_put32(r + 12, fault == 207 ? 31 : 32);
			auth_live = false;
		} else {
			assert(c == 0x113);
			g5_put32(r, auth_live || fault == 205 ? 0 : (uint32_t)-28);
			auth_live = false;
		}
		return 0;
	}
	if (request == TEE_IOC_INVOKE && fd == 33) {
		struct tee_ioctl_buf_data *buf = ptr;
		struct tee_ioctl_invoke_arg *a = (void *)(uintptr_t)buf->buf_ptr;
		assert(a->session == 32 && a->num_params == 2);
		assert(client_refs == 1 && power && key_client_refs == 1 && !key_loader_refs);
		if (enrollment_run && sends == 8) {
			assert(a->params[0].a == 0 && a->params[0].b == 122);
			assert(a->params[1].a == 1024 && a->params[1].b == 128);
			uint8_t *data = buffers[a->params[0].c].data;
			assert(g5_get32(data) == 0x1002 && g5_get32(data + 4) == 2001000);
			static const uint8_t challenge[] = {1, 2, 3, 4, 5, 6, 7, 8};
			assert(!memcmp(data + 8, challenge, 8));
			assert(g5_get32(data + 16) == 32 && g5_get32(data + 20) == 58);
			assert(g5_get32(data + 24) == 90 && g5_get32(data + 28) == 32);
			for (unsigned i = 32; i < 90; i++)
				assert(data[i] == 0xa5);
			for (unsigned i = 90; i < 122; i++)
				assert(data[i] == 0x57);
			credential_sends++;
			a->ret = 0;
			g5_put32(data + 1024, fault == 60 ? 30000 : 0);
			g5_put32(data + 1028, 12);
			g5_put32(data + 1032, 69);
			uint8_t *token = data + 1036;
			memcpy(token + 1, challenge, 8);
			token[28] = 1;
			memset(token + 37, 0x93, 32);
			if (fault == 61)
				token[1] ^= 1;
			return 0;
		}
		assert(a->params[0].a == 0 && a->params[0].b == 8);
		assert(a->params[1].a == 64 && a->params[1].b == 256);
		uint8_t *data = buffers[a->params[0].c].data;
		const uint8_t request_bytes[] = {5, 2, 0, 0, 2, 0, 0, 0};
		assert(!memcmp(data, request_bytes, sizeof(request_bytes)));
		a->ret = 0;
		g5_put32(data + 64 + 4, 12);
		g5_put32(data + 64 + 8, fault == 51 ? 245 : 152);
		memset(data + 64 + 12, 0xa5, 152);
		key_sends++;
		return 0;
	}
	assert(request == TEE_IOC_INVOKE && fd == 21 && !load_refs && client_refs && power);
	struct tee_ioctl_buf_data *buf = ptr;
	struct tee_ioctl_invoke_arg *a = (void *)(uintptr_t)buf->buf_ptr;
	assert(a->session == 22 && a->num_params == 4 && !a->func);
	struct tee_ioctl_param *p = a->params;
	assert(p[0].attr == 5 && !p[0].a && p[0].b == 64);
	assert(p[1].attr == 6 && !p[1].a && p[1].b == 64 && p[1].c == p[0].c);
	assert(p[2].attr == 1 && !p[2].a && p[2].b == 4 && !p[2].c);
	bool quality_command = quality_run && sends == 5;
	bool key_command =
	    (key_run || enrollment_run || inventory_run || deletion_run || match_run) && sends == 5;
	assert(p[3].attr == 7 && p[3].a == 4096 && p[3].b == (quality_command ? 393216 : 4096) &&
	       p[3].c == p[0].c);
	uint8_t *data = buffers[p[0].c].data, *payload = data + 4096;
	const unsigned module[] = {1002, 1002, 1002, 1002, 1001, 1002, 1002};
	const unsigned ids[] = {9, 0, 1, 2, 0, 3, 101}, sizes[] = {32, 28, 44, 272, 40, 56, 80};
	if ((match_run || deletion_run) && sends >= 8 && g5_get32(payload + 4) == 1000 &&
	    g5_get32(payload + 8) == 8) {
		assert(!illuminated && g5_get32(data + 8) == 28);
		session_cancels++;
	} else if ((inventory_run || ((match_run || deletion_run) && sends < 10)) && sends >= 5) {
		const unsigned inventory_ids[] = {10, 0, 1, 7, 5, 8};
		const unsigned inventory_sizes[] = {284, 288, 40, 112, 40, 28};
		assert(sends < 11 && g5_get32(payload + 4) == 1000);
		assert(g5_get32(payload + 8) == inventory_ids[sends - 5]);
		assert(g5_get32(data + 8) == inventory_sizes[sends - 5]);
		assert(!illuminated && !light_requests && !credential_sends);
		if (sends == 7) {
			assert(g5_get32(payload + 28) == 2001000);
			assert(g5_get64(payload + 32) == (match_run ? 0x1122334455667788 : 0));
		} else if (sends == 8) {
			for (unsigned off = 28; off < 112; off += 4)
				assert(g5_get32(payload + off) == UINT32_MAX);
			if (fault != 108) {
				g5_put32(payload + 28, fault == 100   ? 0
						       : fault == 101 ? 11
						       : fault == 172 ? 1
								      : 2);
				g5_put32(payload + 32, fault == 102 ? 2001001 : 2001000);
				g5_put32(payload + 36, 2001000);
				g5_put32(payload + 72, fault == 160 ? 8 : 7);
				g5_put32(payload + 76, fault == 103   ? 7
						       : fault == 104 ? 0
						       : fault == 105 ? UINT32_MAX
								      : 9);
			}
		} else if (sends == 9) {
			assert(g5_get32(payload + 32) == UINT32_MAX &&
			       g5_get32(payload + 36) == UINT32_MAX);
			if (fault != 106)
				g5_put64(payload + 32,
					 fault == 100 || fault == 107 ? 0 : 0x1234567887654321);
		}
	} else if (deletion_run && sends >= 10) {
		assert(g5_get32(payload + 4) == 1000 && !illuminated);
		assert(!light_requests && !credential_sends);
		if (sends == 10) {
			assert(g5_get32(payload + 8) == 6 && g5_get32(data + 8) == 120);
			assert(g5_get32(payload + 28) == 2001000 && g5_get32(payload + 32) == 7);
			assert(g5_get32(payload + 36) == UINT32_MAX);
			deletions++;
			g5_put32(payload + 36, fault == 161 ? 0 : fault == 162 ? 2 : 1);
			g5_put32(payload + 40, fault == 163 ? 9 : 7);
			g5_put32(payload + 80, fault == 164 ? 2001001 : 2001000);
		} else if (sends == 11) {
			assert(g5_get32(payload + 8) == 7 && g5_get32(data + 8) == 112);
			g5_put32(payload + 28, fault == 169 || fault == 172 ? 0 : 1);
			g5_put32(payload + 32, fault == 171 ? 2001001 : 2001000);
			g5_put32(payload + 72, fault == 168 ? 7 : fault == 170 ? 11 : 9);
		} else {
			assert(sends == 12 && g5_get32(payload + 8) == 5);
			g5_put64(payload + 32, fault == 173   ? UINT64_MAX
					       : fault == 172 ? 0
							      : 0x2234567887654321);
		}
	} else if (match_run && sends >= 10) {
		unsigned module_id = g5_get32(payload + 4), command_id = g5_get32(payload + 8);
		if (module_id == 1002) {
			assert(illuminated && sends < 12);
			assert(command_id == (sends == 10 ? 3 : 101));
			assert(g5_get32(data + 8) == (sends == 10 ? 56 : 80));
			if (sends == 10) {
				assert(!g5_get32(payload + 28));
				assert(g5_get32(payload + 32) == 2 && g5_get64(payload + 40) == 1);
			} else {
				assert(g5_get64(payload + 32) == 1);
				assert(g5_get32(payload + 44) == 540 &&
				       g5_get32(payload + 48) == 1910);
			}
		} else if (module_id == 1001) {
			assert(!illuminated && sends == 12 && command_id == 2);
			assert(g5_get32(data + 8) == 176 && g5_get64(payload + 0x88) == 1);
			assert(payload[0x90] == 1 && !payload[0x91]);
			assert(g5_get64(payload + 0xa8) == 1000000000);
			assert(!g5_get32(payload + 0x1c) && !g5_get32(payload + 0x24));
			assert(g5_get32(payload + 0x2c) == UINT32_MAX);
			assert(g5_get32(payload + 0x30) == UINT32_MAX);
			uint8_t *token = payload + 0x3c;
			assert(!token[0] && token[28] == 2);
			for (unsigned i = 0; i < 32; i++)
				assert(!token[37 + i]);
			if (fault != 120) {
				g5_put32(payload + 0x2c, 2001000);
				g5_put32(payload + 0x30, 7);
				payload[0x91] = 1;
				g5_put64(token + 1, 0x1122334455667788);
				g5_put64(token + 9, 0x0102030405060708);
				g5_put64(token + 17, 0x1234567887654321);
				token[36] = 7;
				memset(token + 37, 0x93, 32);
			}
			if (fault == 121)
				token[1] ^= 1;
		} else {
			assert(module_id == 1000 && command_id == 8 && !illuminated);
			session_cancels++;
		}
	} else if (session_run && sends >= 9) {
		unsigned module_id = g5_get32(payload + 4), command_id = g5_get32(payload + 8);
		if (module_id == 1002) {
			assert(illuminated && frame_stage < 2);
			assert(command_id == (frame_stage ? 101 : 3));
			assert(g5_get32(data + 8) == (frame_stage ? 80 : 56));
			frame_stage++;
		} else if (module_id == 1001) {
			assert(!illuminated && command_id == 1 && frame_stage == 2);
			assert(g5_get32(data + 8) == 56);
			assert(g5_get32(payload + 28) == UINT32_MAX &&
			       g5_get32(payload + 32) == UINT32_MAX);
			assert(payload[40] == 0xff && payload[41] == 0xff);
			frame_stage = 0;
			session_samples++;
			if (fault != 84) {
				g5_put32(payload + 28, 2001000);
				g5_put32(payload + 32, fault == 83 && session_samples == 2 ? 8 : 7);
				payload[40] = session_samples < 2 || fault == 87 ? 1 : 0;
				payload[41] = 0;
				g5_put32(payload + 44, 0);
				g5_put32(payload + 48, 0x417);
			}
		} else {
			assert(module_id == 1000 && !illuminated);
			if (command_id == 9) {
				assert(
				    g5_get32(data + 8) == 36 &&
				    session_samples ==
					((fault == 111 || fault == 152 || fault == 153) ? 3U : 2U));
				assert(g5_get32(payload + 28) == 2001000 &&
				       g5_get32(payload + 32) == 7);
				assert(!session_saves++ && !session_cancels && !session_posts);
			} else if (command_id == 8) {
				assert(g5_get32(data + 8) == 28 && !session_cancels++ &&
				       !session_posts);
			} else {
				assert(command_id == 4 && g5_get32(data + 8) == 28);
				assert(session_saves || session_cancels);
				assert(!session_posts++);
			}
		}
	} else if (sample_run && sends >= 9) {
		const unsigned sample_modules[] = {1002, 1002, 1001, 1000};
		const unsigned sample_ids[] = {3, 101, 1, 4}, sample_sizes[] = {56, 80, 56, 28};
		assert(sends < 13 && g5_get32(payload + 4) == sample_modules[sends - 9]);
		assert(g5_get32(payload + 8) == sample_ids[sends - 9]);
		assert(g5_get32(data + 8) == sample_sizes[sends - 9]);
		if (sends < 11)
			assert(illuminated && light_requests == 1 && !light_releases);
		else
			assert(!illuminated && light_releases == 1);
		if (sends == 11) {
			assert(g5_get32(payload + 28) == UINT32_MAX &&
			       g5_get32(payload + 32) == UINT32_MAX);
			assert(payload[40] == 0xff && payload[41] == 0xff && !payload[52]);
			if (fault != 72) {
				g5_put32(payload + 28, 2001000);
				g5_put32(payload + 32, 7);
				payload[40] = 25;
				payload[41] = 0;
				g5_put32(payload + 44, 0);
				g5_put32(payload + 48, 0x417);
			}
		}
	} else if (enrollment_run && sends >= 5) {
		const unsigned enroll_ids[] = {10, 0, 2, 3, 4},
			       enroll_sizes[] = {284, 288, 40, 108, 28};
		assert(sends < 10 && g5_get32(payload + 4) == 1000);
		assert(g5_get32(payload + 8) == enroll_ids[sends - 5]);
		assert(g5_get32(data + 8) == enroll_sizes[sends - 5]);
	} else {
		assert(sends < 7 &&
		       g5_get32(payload + 4) == (key_command	   ? 1000
						 : quality_command ? 1003
								   : module[sends]) &&
		       g5_get32(payload + 8) == (key_command	   ? 10
						 : quality_command ? 9
								   : ids[sends]));
		assert(g5_get32(data + 8) == (key_command	? 284
					      : quality_command ? 390312
								: sizes[sends]));
	}
	assert(g5_get32(data + 12) == sends + 1);
	assert(g5_get32(data + 16) == 1000000 && g5_get32(data + 4) == 0);
	assert(g5_get32(data + 24) == 0 && g5_get32(data + 28) == UINT32_MAX);
	assert(g5_get32(payload + 12) == UINT32_MAX);
	if (sends == 3)
		assert(g5_get32(payload + 268) == 1);
	if ((sends == 5 && !quality_command && !key_command) || (sample_run && sends == 9))
		assert(g5_get32(payload + 28) == 1 && g5_get32(payload + 32) == 1 &&
		       g5_get32(payload + 40) == 1);
	if ((sends == 6 && !enrollment_run && !inventory_run && !deletion_run && !match_run) ||
	    (sample_run && sends == 10))
		assert(g5_get32(payload + 32) == 1 && g5_get32(payload + 44) == 540 &&
		       g5_get32(payload + 48) == 1910 && g5_get32(payload + 60) == 0x42a80000);
	if ((enrollment_run || inventory_run || deletion_run || match_run) && sends == 6) {
		assert(g5_get32(payload + 28) == 2001000);
		assert(!strcmp((char *)payload + 32, "/data/vendor/fpdata/mobile-nixos"));
	}
	if (enrollment_run && sends == 7) {
		g5_put64(payload + 32, fault == 62 ? 0 : 0x0807060504030201);
	}
	if (enrollment_run && sends == 8) {
		assert(g5_get32(payload + 28) == 2001000 && !payload[32]);
		assert(credential_sends == 1 && !key_loader_refs && !key_client_refs);
		assert(!payload[33] && payload[34] == 1 && payload[41] == 8 && payload[61] == 1);
		for (unsigned i = 70; i < 102; i++)
			assert(payload[i] == 0x93);
		for (unsigned i = 102; i < 108; i++)
			assert(!payload[i]);
	}
	if (key_command) {
		assert(key_sends == 1 && !key_loader_refs && !key_client_refs);
		assert(!light_requests && !illuminated);
		assert(g5_get32(payload + 28) == 0 && g5_get32(payload + 32) == 12 &&
		       g5_get32(payload + 36) == 152);
		for (unsigned i = 40; i < 192; i++)
			assert(payload[i] == 0xa5);
		for (unsigned i = 192; i < 284; i++)
			assert(!payload[i]);
	} else if (quality_command) {
		assert(illuminated && light_requests == 1 && !light_releases);
		assert(buffers[p[0].c].size == 397312);
		assert(g5_get32(payload + 28) == 0 && payload[32] == 0);
		assert(g5_get32(payload + 36) == UINT32_MAX);
		assert(g5_get32(payload + 40) == UINT32_MAX);
		const uint32_t geometry[] = {540, 1910, 540, 1910, 0x42a80000, 127};
		for (unsigned i = 0; i < 6; i++)
			assert(g5_get32(payload + 390288 + i * 4) == geometry[i]);
		assert(payload[390268] == 0);
		if (fault != 43) {
			g5_put32(payload + 36, fault == 44 ? UINT32_MAX : 52);
			g5_put32(payload + 40, 61);
			payload[44] = fault == 45 ? 2 : 0;
		}
		payload[390267] = 0xa5; /* Wiping must include the whole large reply. */
		if (fault == 42)
			illuminated = false;
	} else {
		assert(!quality_run || !illuminated);
	}
	if (sample_run && fault == 70 && sends == 10) {
		sends++;
		return fail();
	}
	if (sample_run && fault == 71 && sends == 10)
		illuminated = false;
	if (match_run && fault == 122 && sends == 11) {
		sends++;
		return fail();
	}
	if (match_run && fault == 123 && sends == 11)
		illuminated = false;
	sends++;
	if (fault >= 21 && fault <= 29 && fault == 20 + (int)sends)
		return fail();
	if (fault == 30) {
		quarantine = true;
		return fail();
	}
	a->ret = 0;
	g5_put32(data + 28, 0);
	g5_put32(payload + 12, 0);
	if (((match_run && fault == 124) || (deletion_run && fault == 174)) &&
	    g5_get32(payload + 4) == 1000 && g5_get32(payload + 8) == 8)
		g5_put32(payload + 12, 9);
	if (match_run && sends == 13 && fault >= 145 && fault <= 149) {
		unsigned status = fault == 145	 ? G5_MATCH_NONE
				  : fault == 146 ? G5_MATCH_AREA
						 : G5_MATCH_QUALITY;
		g5_put32(data + 28, status);
		g5_put32(payload + 12, fault == 148 ? G5_MATCH_NONE : status);
		if (fault == 149)
			a->ret = 9;
	}
	if (session_run && g5_get32(payload + 4) == 1001 && g5_get32(payload + 8) == 1 &&
	    ((fault == 110 && session_samples == 1) ||
	     (fault >= 111 && fault <= 114 && session_samples == 2) || fault == 115)) {
		g5_put32(data + 28, fault == 112 ? 9 : 0x417);
		g5_put32(payload + 12, 0x417);
		if (fault == 113)
			a->ret = 9; /* A TEE failure must not become an application retry. */
		if (fault == 114)
			g5_put32(payload + 8, 2);
	}

	if (session_run && g5_get32(payload + 4) == 1001 && g5_get32(payload + 8) == 1 &&
	    ((fault >= 150 && fault <= 151 && session_samples == 1) ||
	     (fault >= 152 && fault <= 156 && session_samples == 2) || fault == 157)) {
		unsigned status = fault == 151 || fault == 153 ? 1013 : 1014;

		g5_put32(data + 28, fault == 154 ? 9 : status);
		g5_put32(payload + 12, status);
		if (fault == 155)
			a->ret = 9;
		if (fault == 156)
			g5_put32(payload + 8, 2);
	}

	if (sends == 3) {
		g5_put32(payload + 28, 3);
		g5_put32(payload + 32, 0);
		g5_put32(payload + 36, 182);
		g5_put32(payload + 40, 132);
	} else if (sends == 4) {
		payload[28 + 0x1c] = 1;
		g5_put32(payload + 28 + 0x0c, 35);
		g5_put32(payload + 28 + 0x10, 65);
		g5_put32(payload + 184, 2);
		g5_put32(payload + 192, 1);
		g5_put32(payload + 264, 64);
	} else if (sends == 5) {
		g5_put32(payload + 28, fault == 6 ? 0 : 1);
		g5_put32(payload + 32, 120);
		g5_put32(payload + 36, 180);
	}
	if (fault == 7)
		g5_put32(data + 28, UINT32_MAX);
	if (fault == 8 || (enrollment_run && fault == 63 && sends == 9))
		g5_put32(payload + 12, 9);
	if (session_run &&
	    ((fault == 82 && sends == 11) ||
	     (fault == 86 && g5_get32(payload + 4) == 1000 && g5_get32(payload + 8) == 9) ||
	     (fault == 88 && g5_get32(payload + 4) == 1000 && g5_get32(payload + 8) == 4)))
		g5_put32(payload + 12, 9);
	if (deletion_run && sends == 11) {
		if (fault == 165)
			g5_put32(data + 28, 9);
		if (fault == 166)
			g5_put32(payload + 12, 9);
		if (fault == 167)
			return fail();
	}
	if ((match_run || deletion_run) && fault >= 130 && fault <= 143 &&
	    sends == (unsigned)fault - 129)
		raise(SIGTERM);
	return 0;
}
static void *test_mmap(void *p, size_t n, int prot, int flags, int fd, off_t off)
{
	(void)p;
	assert(prot == (PROT_READ | PROT_WRITE) && flags == MAP_SHARED && !off);
	assert(fd > 40 && buffers[fd - 40].size == n);
	return buffers[fd - 40].data;
}
static int test_munmap(void *p, size_t n)
{
	for (unsigned i = 1; i <= allocations; i++)
		if (buffers[i].data == p) {
			assert(buffers[i].size == n);
			for (size_t j = 0; j < n; j++)
				assert(!((uint8_t *)p)[j]);
			free(p);
			buffers[i].data = NULL;
			return 0;
		}
	abort();
}
static int test_fstat(int fd, struct stat *st)
{
	assert(fd == 34 || fd == 35);
	*st = (struct stat){
	    .st_mode = S_IFREG | 0600, .st_uid = geteuid(), .st_size = fd == 34 ? 32 : 58};
	return 0;
}
static ssize_t test_read(int fd, void *p, size_t n)
{
	if (fd == STDIN_FILENO) {
		assert(session_run && n == 1 && !illuminated && client_refs == 1);
		if (!session_input[input_position])
			return 0;
		*(char *)p = session_input[input_position++];
		return 1;
	}
	if (fd == 34 || fd == 35) {
		if (credential_reads[fd - 34]++) {
			assert(n == 1);
			return 0;
		}
		assert(n == (fd == 34 ? 32 : 58));
		memset(p, fd == 34 ? 0x57 : 0xa5, n);
		if (match_run && fd == 35) {
			/* Resident Qualcomm Gatekeeper returns the original version-zero layout. */
			((uint8_t *)p)[0] = 0;
			g5_put64((uint8_t *)p + 1, 0x0102030405060708);
			((uint8_t *)p)[57] = 1;
		}
		return n;
	}
	if (fd == 11) {
		assert(n >= 2);
		memcpy(p, illuminated ? "1\n" : "0\n", 2);
		return 2;
	}
	assert(fd == 10 && n >= 2);
	memcpy(p, quarantine ? "Y\n" : "N\n", 2);
	return 2;
}
static ssize_t test_write(int fd, const void *p, size_t n)
{
	assert(fd == 11 && n == 2);
	if (!memcmp(p, "1\n", 2)) {
		assert(((quality_run && sends == 5) || (sample_run && sends == 9) ||
			(match_run && sends == 10) ||
			(session_run && sends >= 9 && frame_stage == 0)) &&
		       !illuminated);
		light_requests++;
		if (fault == 41) {
			errno = EBUSY;
			return -1;
		}
		illuminated = true;
		if (fault == 40)
			return fail();
	} else {
		assert(!memcmp(p, "0\n", 2));
		light_releases++;
		illuminated = false;
	}
	return 2;
}
static int test_clock(clockid_t c, struct timespec *p)
{
	assert(c == CLOCK_REALTIME || c == CLOCK_MONOTONIC);
	*p = (struct timespec){.tv_sec = 1000};
	return 0;
}
static int test_poll(struct pollfd *fds, nfds_t count, int timeout)
{
	assert(session_run && count == 1 && fds[0].fd == STDIN_FILENO);
	assert(fds[0].events == POLLIN && timeout > 0 && timeout <= 600000);
	assert(!illuminated && !key_loader_refs && !key_client_refs);
	if (sends == 9)
		for (unsigned i = 1; i <= allocations; i++)
			if (buffers[i].data && buffers[i].size == G5_BYTES)
				for (size_t j = 0; j < G5_BYTES; j++)
					assert(!((uint8_t *)buffers[i].data)[j]);
	if (fault == 90)
		return 0;
	if (fault == 144) {
		raise(SIGTERM);
		errno = EINTR;
		return -1;
	}
	fds[0].revents = session_input[input_position] ? POLLIN : POLLHUP;
	return 1;
}
static void run_case(int mode, const char *action, int expected)
{
	allocations = load_refs = client_refs = sends = stops = starts = 0;
	fault = mode;
	quarantine = power = board_open = illuminated = false;
	quality_run = !strcmp(action, "quality");
	sample_run = !strcmp(action, "enrollment-sample");
	inventory_run = !strcmp(action, "inventory");
	deletion_run = !strcmp(action, "delete-template");
	deletions = 0;
	verify_run = !strcmp(action, "verify-token-sample");
	match_run = verify_run || !strcmp(action, "match-sample");
	auth_loader_refs = auth_client_refs = auth_commands = auth_begins = 0;
	auth_live = false;
	session_run = !strcmp(action, "enrollment-session");
	enrollment_run = session_run || sample_run || !strcmp(action, "authorize-enrollment");
	session_samples = session_saves = session_cancels = session_posts = frame_stage = 0;
	input_position = 0;
	credential_reads[0] = credential_reads[1] = credential_sends = 0;
	key_run = !strcmp(action, "token-key");
	key_loader_refs = key_client_refs = key_sends = 0;
	light_requests = light_releases = 0;
	char *argv[] = {
	    "test", (char *)action, "2001000", "/run/test-gk-secret", "/run/test-gk-handle", NULL};
	if (match_run)
		argv[3] = "/run/test-gk-handle";
	if (verify_run)
		argv[4] = (char *)proof_name;
	if (deletion_run)
		argv[3] = "7";
	assert(client_main((enrollment_run || verify_run) ? 5
			   : inventory_run		  ? 3
			   : (match_run || deletion_run)  ? 4
							  : 2,
			   argv) == expected);
	assert(!load_refs && !client_refs && !board_open && !illuminated);
	assert(!key_loader_refs && !key_client_refs && !auth_loader_refs && !auth_client_refs);
	for (unsigned i = 1; i <= allocations; i++)
		assert(!buffers[i].data);
	if (match_run && !starts)
		assert(!power && !stops);
	else if (mode == 30 || (match_run && (mode == 204 || mode == 206)))
		assert(power && !stops);
	else if (mode != 5 && mode != 179)
		assert(!power && stops == 1);
}
static void test_policy_reply(void)
{
	for (unsigned auth = 0; auth < 3; auth++) {
		uint8_t data[G5_BYTES];
		struct g5_result result = {.completed = 3};
		assert(g5_prepare(data, sizeof(data), 3, 0, &result) == 0);
		uint8_t *p = data + G5_PAGE;
		g5_put32(data + 28, 0);
		g5_put32(p + 12, 0);
		g5_put32(p + 184, 2);
		g5_put32(p + 192, 1);
		g5_put32(p + 264, 64);
		p[28 + 0x1c] = auth;
		g5_put32(p + 28 + 0x0c, 35);
		g5_put32(p + 28 + 0x10, 65);
		int ret = g5_validate(data, sizeof(data), 3, &result);
		if (auth == 2) {
			assert(ret == -EPROTO && !result.policy_valid && result.completed == 3);
		} else {
			assert(!ret && result.policy_valid && result.auth_token_required == !!auth);
			assert(result.minimum_image_quality == 35 &&
			       result.minimum_valid_area == 65);
		}
	}
}
static void test_matching_reply(void)
{
	/* Mutate each trust boundary in an otherwise complete firmware response. */
	for (unsigned fault_field = 0; fault_field <= 16; fault_field++) {
		uint8_t data[G5_BYTES];
		struct g5_result result = {
		    .completed = 12,
		    .flags = 1,
		    .match_requested = true,
		    .key_valid = true,
		    .group = 2001000,
		    .authentication_started = true,
		    .inventory_valid = true,
		    .authenticator_valid = true,
		    .finger_count = 1,
		    .fingers = {7},
		    .authenticator_id = 0x1234567887654321,
		    .operation_id = 0x1122334455667788,
		    .secure_user_id = 0x0102030405060708,
		};
		assert(!g5_prepare(data, sizeof(data), 12, 0, &result));
		uint8_t *p = data + G5_PAGE, *token = p + 0x3c;
		g5_put32(data + 28, 0);
		g5_put32(p + 12, 0);
		g5_put32(p + 0x2c, result.group);
		g5_put32(p + 0x30, 7);
		p[0x91] = 1;
		g5_put64(token + 1, result.operation_id);
		g5_put64(token + 9, result.secure_user_id);
		g5_put64(token + 17, result.authenticator_id);
		token[35] = 1;
		token[36] = 7;
		memset(token + 37, 0x93, 32);
		switch (fault_field) {
		case 1:
			p[0x2c] ^= 1;
			break;
		case 2:
			g5_put32(p + 0x30, 8);
			break;
		case 3:
			p[0x91] = 0;
			break;
		case 4:
			token[0] = 1;
			break;
		case 5:
			token[1] ^= 1;
			break;
		case 6:
			token[9] ^= 1;
			break;
		case 7:
			token[17] ^= 1;
			break;
		case 8:
			token[28] = 1;
			break;
		case 9:
			memset(token + 29, 0, 8);
			break;
		case 10:
			memset(token + 37, 0, 32);
			break;
		case 11:
			result.finger_count = 0;
			break;
		case 12:
			result.authenticator_valid = false;
			break;
		case 13:
			g5_put32(data + 28, 1008);
			break;
		case 14:
			g5_put32(p + 12, 1008);
			break;
		case 15:
			memset(token + 29, 0xff, 8);
			break;
		case 16:
			g5_put32(p + 8, 1);
			break;
		}
		int ret = g5_validate(data, sizeof(data), 12, &result);
		assert((ret == 0) == (fault_field == 0));
		assert(result.match_valid == (fault_field == 0));
		if (!ret)
			assert(result.finger_id == 7 && result.token_timestamp == 263);
	}
}
static void test_deletion(void)
{
	/* Malformed CLI identities must never reach the device or delete-all ABI. */
	const char *invalid[] = {"0", "4294967295", "4294967296", "-1", "", "7junk"};
	for (unsigned i = 0; i < sizeof(invalid) / sizeof(invalid[0]); i++) {
		char *args[] = {"test", "delete-template", "2001000", (char *)invalid[i], NULL};
		assert(client_main(4, args) == 2);
		assert(!allocations && !starts && !deletions && !board_open);
	}
	for (unsigned last = 0; last < 2; last++) {
		run_case(last ? 172 : 0, "delete-template", 0);
		assert(sends == 14 && deletions == 1 && session_cancels == 1);
		assert(!light_requests && !credential_sends);
	}
	/* Missing target and empty inventory are idempotent, without mutation. */
	for (unsigned empty = 0; empty < 2; empty++) {
		run_case(empty ? 100 : 160, "delete-template", 0);
		assert(sends == 11 && !deletions && session_cancels == 1);
	}
	for (int failure = 101; failure <= 108; failure++) {
		run_case(failure, "delete-template", 1);
		assert(!deletions && session_cancels == 1);
	}
	/* Wrong acknowledgment, transport, inventory, authenticator and cleanup. */
	for (int failure = 161; failure <= 174; failure++) {
		if (failure == 172)
			continue;
		run_case(failure, "delete-template", 1);
		assert(deletions == 1 && session_cancels == 1);
	}
	for (int boundary = 130; boundary <= 143; boundary++) {
		run_case(boundary, "delete-template", 1);
		assert(cancelled && session_cancels == (boundary >= 137 ? 1 : 0));
		assert(deletions == (boundary >= 140 ? 1 : 0));
	}
	run_case(179, "delete-template", 1);
	assert(deletions == 1 && session_cancels == 1);
}
int main(void)
{
	test_deletion();
	/* Desktop authentication must validate a fresh HAT before reporting a match. */
	run_case(0, "match-sample", 0);
	assert(!auth_live && auth_commands == 4 && auth_begins == 1);
	for (int i = 200; i <= 208; i++) {
		if (i != 202)
			run_case(i, "match-sample", 1);
	}
	for (unsigned i = 0; i < 4; i++) {
		proof_name = (const char *const[]){"valid", "mac", "identity", "stale"}[i];
		run_case(0, "verify-token-sample", 0);
		assert(!auth_live && auth_commands == (i == 3 ? 6 : 4));
		assert(sends == 14 && session_cancels == 1 && light_releases == 1);
	}
	proof_name = "valid";
	for (int i = 200; i <= 208; i++) {
		if (i == 202)
			continue;
		run_case(i, "verify-token-sample", 1);
		if (i == 204)
			assert(auth_commands == 3);
	}
	proof_name = "mac";
	run_case(202, "verify-token-sample", 1);
	proof_name = "valid";
	run_case(145, "verify-token-sample", 1);
	assert(!auth_live && auth_commands == 3);
	test_policy_reply();
	test_matching_reply();
	for (int outcome = 145; outcome <= 149; outcome++) {
		run_case(outcome, "match-sample", 1);
		assert(sends == 14 && session_cancels == 1 && light_releases == 1);
	}
	for (int boundary = 130; boundary <= 143; boundary++) {
		run_case(boundary, "match-sample", 1);
		assert(cancelled && !power && !illuminated);
		assert(session_cancels == (boundary >= 137 ? 1 : 0));
	}
	run_case(144, "enrollment-session", 1);
	assert(cancelled && !session_saves && session_cancels == 1 && session_posts == 1);
	run_case(0, "match-sample", 0);
	assert(sends == 14 && key_sends == 1 && !credential_sends && session_cancels == 1 &&
	       light_requests == 1 && light_releases == 1);
	for (int failure = 120; failure <= 121; failure++) {
		run_case(failure, "match-sample", 1);
		assert(sends == 14 && session_cancels == 1 && light_releases == 1);
	}
	for (int failure = 122; failure <= 124; failure++) {
		run_case(failure, "match-sample", 1);
		assert(session_cancels == 1 && light_releases == 1);
		assert(sends == (failure == 124 ? 14 : 13));
	}
	for (int failure = 100; failure <= 108; failure++) {
		run_case(failure, "match-sample", 1);
		assert(session_cancels == 1 && !light_requests && !credential_sends);
	}
	run_case(0, "inventory", 0);
	assert(sends == 11 && key_sends == 1 && !credential_sends && !light_requests);
	run_case(100, "inventory", 0);
	assert(sends == 11 && key_sends == 1 && !credential_sends && !light_requests);
	for (int failure = 101; failure <= 108; failure++) {
		run_case(failure, "inventory", 1);
		assert(sends == (failure == 106 || failure == 107 ? 10 : 9));
		assert(!credential_sends && !light_requests);
	}
	run_case(0, "enrollment-session", 0);
	assert(session_samples == 2 && session_saves == 1 && !session_cancels &&
	       session_posts == 1);
	assert(starts == 1 && credential_sends == 1 && key_sends == 1 && light_requests == 2);
	run_case(110, "enrollment-session", 0);
	assert(session_samples == 2 && session_saves == 1 && !session_cancels &&
	       session_posts == 1);
	session_input = "sample\nsample\nsample\nsave\n";
	run_case(111, "enrollment-session", 0);
	assert(session_samples == 3 && session_saves == 1 && !session_cancels &&
	       session_posts == 1);
	assert(starts == 1 && credential_sends == 1 && key_sends == 1 && light_requests == 3);
	for (int failure = 112; failure <= 114; failure++) {
		run_case(failure, "enrollment-session", 1);
		assert(session_samples == 2 && !session_saves && session_cancels == 1 &&
		       session_posts == 1);
	}

	for (int retry = 152; retry <= 153; retry++) {
		run_case(retry, "enrollment-session", 0);
		assert(session_samples == 3 && session_saves == 1 && !session_cancels &&
		       session_posts == 1 && starts == 1 && light_requests == 3);
	}
	for (int failure = 154; failure <= 156; failure++) {
		run_case(failure, "enrollment-session", 1);
		assert(session_samples == 2 && !session_saves && session_cancels == 1 &&
		       session_posts == 1);
	}
	session_input = "sample\nsample\nsave\n";
	for (int retry = 150; retry <= 151; retry++) {
		run_case(retry, "enrollment-session", 0);
		assert(session_samples == 2 && session_saves == 1 && !session_cancels &&
		       session_posts == 1 && starts == 1 && light_requests == 2);
	}
	/* A retry must never make the preceding accepted sample eligible to save. */
	run_case(152, "enrollment-session", 1);
	assert(session_samples == 2 && !session_saves && session_cancels == 1 &&
	       session_posts == 1);

	session_input = "sample\nsample\nsave\n";
	run_case(111, "enrollment-session", 1);
	assert(session_samples == 2 && !session_saves && session_cancels == 1 &&
	       session_posts == 1);
	for (int failure = 82; failure <= 84; failure++) {
		run_case(failure, "enrollment-session", 1);
		assert(!session_saves && session_cancels == 1 && session_posts == 1);
	}
	run_case(86, "enrollment-session", 1);
	assert(session_samples == 2 && session_saves == 1 && session_cancels == 1 &&
	       session_posts == 1);
	run_case(88, "enrollment-session", 1);
	assert(session_samples == 2 && session_saves == 1 && !session_cancels &&
	       session_posts == 1);
	for (int failure = 60; failure <= 63; failure++) {
		run_case(failure, "enrollment-session", 1);
		assert(!session_samples && !session_saves && !session_cancels && !session_posts);
	}
	run_case(90, "enrollment-session", 1);
	assert(!session_samples && !session_saves && session_cancels == 1 && session_posts == 1);
	const char *invalid_actions[] = {"save\n",
					 "sample\nsave\n",
					 "sample\n",
					 "",
					 "unknown\n",
					 "012345678901234567890\n",
					 "sample\nsample\nsample\n"};
	for (unsigned i = 0; i < sizeof(invalid_actions) / sizeof(invalid_actions[0]); i++) {
		session_input = invalid_actions[i];
		run_case(0, "enrollment-session", 1);
		assert(!session_saves && session_cancels == 1 && session_posts == 1);
	}
	session_input = "cancel\n";
	run_case(0, "enrollment-session", 0);
	assert(!session_samples && !session_saves && session_cancels == 1 && session_posts == 1);
	char excessive_samples[100 * 7 + 1] = {};
	for (unsigned i = 0; i < 100; i++)
		memcpy(excessive_samples + i * 7, "sample\n", 7);
	session_input = excessive_samples;
	run_case(87, "enrollment-session", 1);
	assert(session_samples == 96 && !session_saves && session_cancels == 1 &&
	       session_posts == 1);
	run_case(115, "enrollment-session", 1);
	assert(session_samples == 96 && !session_saves && session_cancels == 1 &&
	       session_posts == 1);

	run_case(157, "enrollment-session", 1);
	assert(session_samples == 96 && !session_saves && session_cancels == 1 &&
	       session_posts == 1);

	run_case(0, "enrollment-sample", 0);
	assert(sends == 13 && key_sends == 1 && credential_sends == 1 && light_requests == 1 &&
	       light_releases == 1);
	for (int i = 70; i <= 72; i++) {
		run_case(i, "enrollment-sample", 1);
		assert(sends == (i == 72 ? 12 : 11) && light_requests == 1 && light_releases == 1);
	}
	run_case(0, "authorize-enrollment", 0);
	assert(sends == 10 && key_sends == 1 && credential_sends == 1 && !light_requests);
	for (int i = 60; i <= 63; i++) {
		run_case(i, "authorize-enrollment", 1);
		assert(sends == (i == 62 ? 8 : i == 63 ? 9 : 8));
		assert(credential_sends == (i == 62 ? 0 : 1) && !light_requests);
	}
	for (int i = 26; i <= 29; i++)
		run_case(i, "authorize-enrollment", 1);
	run_case(0, "initialize", 0);
	assert(sends == 5);
	run_case(0, "token-key", 0);
	assert(sends == 6 && key_sends == 1 && !light_requests);
	for (int i = 50; i <= 51; i++) {
		run_case(i, "token-key", 1);
		assert(sends == 5 && key_sends == (i == 51));
	}
	run_case(26, "token-key", 1);
	assert(sends == 6 && key_sends == 1 && !light_requests);
	run_case(0, "capture", 0);
	assert(sends == 7);
	run_case(0, "quality", 0);
	assert(sends == 6 && light_requests == 1 && light_releases == 1);
	for (int i = 40; i <= 45; i++) {
		run_case(i, "quality", 1);
		assert(light_requests == 1 && light_releases == (i == 41 ? 0 : 1));
	}
	run_case(26, "quality", 1);
	assert(light_requests == 1 && light_releases == 1);
	run_case(6, "quality", 1);
	assert(!light_requests && !light_releases);
	run_case(4, "quality", 1);
	assert(!light_requests && !light_releases);
	run_case(0, "power-off", 0);
	assert(!starts && !sends);
	for (int i = 1; i <= 8; i++)
		run_case(i, "capture", 1);
	for (int i = 21; i <= 27; i++)
		run_case(i, "capture", 1);
	run_case(30, "capture", 1);
	uint8_t data[G5_BYTES];
	struct g5_result result = {};
	/* A full trusted enrollment store is not a transport failure. */
	g5_packet(data, sizeof(data), &g5_enroll_command, 0, 0);
	g5_put32(data + 28, 1007);
	g5_put32(data + G5_PAGE + 12, 1007);
	assert(g5_status(data, &g5_enroll_command) == 1007);
	g5_put32(data + 28, 0);
	assert(g5_status(data, &g5_enroll_command) == -EREMOTEIO);
	assert(g5_prepare(data, sizeof(data), 1, 0, &result) == -EINVAL);
	assert(g5_validate(data, sizeof(data), 7, &result) == -EINVAL);
	memset(data, 0xa5, sizeof(data));
	result = (struct g5_result){.completed = 5, .flags = 1, .quality_requested = true};
	assert(g5_prepare(data, sizeof(data), 5, 0, &result) == -EMSGSIZE);
	assert(g5_validate(data, sizeof(data), 5, &result) == -EMSGSIZE);
	for (size_t i = 0; i < sizeof(data); i++)
		assert(data[i] == 0xa5);
	char *argv[] = {"test", "enroll", NULL};
	assert(client_main(2, argv) == 2);
	puts("Userspace packets, session ownership, fault cleanup and calibration gate passed");
}

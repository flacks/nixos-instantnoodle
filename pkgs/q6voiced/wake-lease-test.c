/* Exercise call ownership against a synthetic expiring mailbox lease. */
#include <assert.h>
#define clock_gettime test_clock_gettime
#define open test_open
#define write test_write
#define close test_close
#define snd_pcm_open test_pcm_open
#define snd_pcm_set_params test_pcm_set_params
#define snd_pcm_prepare test_pcm_prepare
#define snd_pcm_close test_pcm_close
#define main daemon_main
#include "q6voiced.c"
#undef main

static int64_t now_ms;
static unsigned int leases, releases, opened, closed;
static bool fail_write;

int test_clock_gettime(clockid_t clock, struct timespec *now)
{
	assert(clock == CLOCK_MONOTONIC);
	now->tv_sec = now_ms / 1000;
	now->tv_nsec = (now_ms % 1000) * 1000000;
	return 0;
}

int test_open(const char *path, int flags, ...)
{
	assert(!strcmp(path, "/test/renew_seconds"));
	assert(flags == (O_WRONLY | O_CLOEXEC | O_NOFOLLOW));
	return 99;
}

ssize_t test_write(int fd, const void *data, size_t length)
{
	assert(fd == 99);
	if (fail_write) {
		errno = ESHUTDOWN;
		return -1;
	}
	if (length == 3 && !memcmp(data, "30\n", 3))
		leases++;
	else {
		assert(length == 2 && !memcmp(data, "1\n", 2));
		assert(opened == closed);
		releases++;
	}
	return length;
}

int test_close(int fd) { assert(fd == 99); return 0; }
int test_pcm_open(snd_pcm_t **pcm, const char *name, snd_pcm_stream_t stream, int mode)
{
	assert(leases > 0); /* The modem is awake before either PCM opens. */
	*pcm = (snd_pcm_t *)(uintptr_t)++opened;
	return 0;
}
int test_pcm_set_params(snd_pcm_t *pcm, snd_pcm_format_t format,
		       snd_pcm_access_t access, unsigned int channels,
		       unsigned int rate, int resample, unsigned int latency)
{
	return 0;
}
int test_pcm_prepare(snd_pcm_t *pcm) { return 0; }
int test_pcm_close(snd_pcm_t *pcm) { closed++; return 0; }

int main(void)
{
	struct q6voiced v = { .wake_lease = "/test/renew_seconds" };

	q6voiced_retry(&v);
	assert(!leases && !releases); /* Idle must not hold a wake vote. */
	update_call(&v, MODEMMANAGER, "/call/1", true);
	assert(leases == 1 && opened == 2);
	update_call(&v, MODEMMANAGER, "/call/2", true);
	assert(leases == 1);
	for (unsigned int i = 1; i <= 100; i++) {
		now_ms += 10000;
		q6voiced_retry(&v);
		assert(leases == i + 1 && !releases);
	}
	update_call(&v, MODEMMANAGER, "/call/1", false);
	assert(!releases && closed == 0);
	update_call(&v, MODEMMANAGER, "/call/2", false);
	assert(releases == 1 && opened == closed);
	q6voiced_close(&v);
	assert(releases == 1);
	update_call(&v, MODEMMANAGER, "/call/3", true);
	fail_write = true;
	now_ms += 10000;
	q6voiced_retry(&v);
	assert(v.lease_failed);
	update_call(&v, MODEMMANAGER, "/call/3", false);
	assert(opened == closed);
	unsigned int before = opened;
	q6voiced_request_open(&v);
	assert(opened == before); /* No new session after a rejected lease. */
	puts("PASS: call-scoped wake lease, overlap, renewal, release and failure");
	return 0;
}

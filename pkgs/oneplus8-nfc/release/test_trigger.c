// SPDX-License-Identifier: GPL-2.0
/* Host test. Race the real one-shot trigger, then drain its fake workqueue. */
#define _GNU_SOURCE
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

typedef uint32_t u32;
typedef int64_t ktime_t;
#define __user
#define DEFINE_MUTEX(name) pthread_mutex_t name = PTHREAD_MUTEX_INITIALIZER
#define mutex_lock(m) assert(pthread_mutex_lock(m) == 0)
#define mutex_unlock(m) assert(pthread_mutex_unlock(m) == 0)
#define DECLARE_WORK(name, fn) struct work_struct name = { .func = fn }
#define scnprintf snprintf /* All expected lines fit. */
#define TRIAL "op8.bb3=1 androidboot.slot_suffix=_a"

struct work_struct { void (*func)(struct work_struct *); };
struct file { unsigned int f_mode; };
enum { FMODE_WRITE = 2, CAP_SYS_ADMIN = 21, SYSTEM_RUNNING = 3 };
static struct file writer = { .f_mode = FMODE_WRITE | 1 };
static bool admin = true;
static int system_state = SYSTEM_RUNNING;
static char *saved_command_line = TRIAL;
static struct { bool retained; } op8_hold;
static ktime_t now = 12345678901LL, op8_start_deadline;
static int system_dfl_long_wq, queues, calls, result;
static bool reject_queue, retain;
static struct work_struct *pending;

static bool capable(int cap)
{
	assert(cap == CAP_SYS_ADMIN);
	return admin;
}

static ktime_t ktime_get_boottime(void) { return now; }
static ktime_t ktime_add_ms(ktime_t t, unsigned int ms) { return t + ms * 1000000LL; }

static bool queue_work(int wq, struct work_struct *work)
{
	assert(wq == system_dfl_long_wq && ++queues == 1);
	assert(op8_start_deadline == now + 250000000);
	if (reject_queue)
		return false;
	pending = work;
	return true;
}

static ssize_t simple_read_from_buffer(char *to, size_t count, loff_t *pos,
				       const char *from, size_t len)
{
	if (*pos < 0)
		return -EINVAL;
	if ((size_t)*pos >= len)
		return 0;
	if (count > len - *pos)
		count = len - *pos;
	memcpy(to, from + *pos, count);
	*pos += count;
	return count;
}

static int op8_run_once(void);
#include "trigger.h"

/* Check both whole reads and fragmented reads within each stable phase. */
static void status(const char *expected)
{
	char buf[64];
	size_t len = strlen(expected);
	loff_t pos = 0;

	assert(len < sizeof(buf));
	assert(op8_status(&writer, buf, 0, &pos) == 0 && pos == 0);
	assert(op8_status(&writer, buf, sizeof(buf), &pos) == (ssize_t)len);
	assert(pos == (loff_t)len && !memcmp(buf, expected, len));
	assert(op8_status(&writer, buf, sizeof(buf), &pos) == 0);
	pos = 0;
	for (size_t i = 0; i < len; i++) {
		assert(op8_status(&writer, buf, 1, &pos) == 1);
		assert(buf[0] == expected[i]);
	}
	assert(op8_status(&writer, buf, 1, &pos) == 0);
}

static void busy(const char *expected)
{
	status(expected);
	assert(op8_submit(&writer, OP8_PULSE, 0) == -EBUSY);
	status(expected);
}

static int op8_run_once(void)
{
	assert(++calls == 1);
	/* The worker must release the control lock before touching the owner. */
	op8_hold.retained = retain;
	busy("op8-bb3-v1 running 0 0\n");
	return result;
}

static void refusals(void)
{
	static const char *const invalid[] = {
		NULL, "", " ", "op8.bb3=1", "androidboot.slot_suffix=_a",
		"op8.bb3=10 androidboot.slot_suffix=_a",
		"xop8.bb3=1 androidboot.slot_suffix=_a",
		"op8.bb3=1 androidboot.slot_suffix=_b",
		"op8.bb3=1 androidboot.slot_suffix=_ab",
		TRIAL " op8.bb3=1", "op8.bb3=0 " TRIAL,
		TRIAL " androidboot.slot_suffix=_a", "androidboot.slot_suffix=_b " TRIAL,
		TRIAL " --", "-- " TRIAL, "mobile-nixos.generation=351 " TRIAL,
		TRIAL " mobile-nixos.generation=", TRIAL "\n", TRIAL "\r",
		TRIAL " x\v--", TRIAL " x\fop8.bb3=0", TRIAL " x\240--",
		"\"" TRIAL "\"",
	};
	struct file read_only = { .f_mode = 1 };

	assert(OP8_PULSE == _IO('N', 0xe3));
	assert(op8_trial_boot(" \tandroidboot.slot_suffix=_a\tinit=/init  op8.bb3=1 "));
	for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); i++) {
		saved_command_line = (char *)invalid[i];
		assert(!op8_trial_boot(saved_command_line));
		assert(op8_submit(&writer, OP8_PULSE, 0) == -ENODEV);
	}
	saved_command_line = TRIAL;
	assert(op8_submit(&writer, _IOW('N', 0xe3, u32), 0) == -ENOTTY);
	assert(op8_submit(&writer, OP8_PULSE, 1) == -EINVAL);
	assert(op8_submit(&read_only, OP8_PULSE, 0) == -EPERM);
	admin = false;
	assert(op8_submit(&writer, OP8_PULSE, 0) == -EPERM);
	admin = true;
	system_state = SYSTEM_RUNNING + 1;
	assert(op8_submit(&writer, OP8_PULSE, 0) == -ENODEV);
	system_state = SYSTEM_RUNNING;
	status("op8-bb3-v1 idle 0 0\n");
	assert(!queues && !pending && !calls && !op8_start_deadline);
}

static pthread_barrier_t barrier;

static void *submit(void *arg)
{
	int ret = pthread_barrier_wait(&barrier);

	assert(!ret || ret == PTHREAD_BARRIER_SERIAL_THREAD);
	*(long *)arg = op8_submit(&writer, OP8_PULSE, 0);
	return NULL;
}

static void race(const char *terminal)
{
	enum { N = 8 };
	pthread_t threads[N];
	long rc[N];
	int winners = 0;

	assert(!pthread_barrier_init(&barrier, NULL, N));
	for (int i = 0; i < N; i++)
		assert(!pthread_create(&threads[i], NULL, submit, &rc[i]));
	for (int i = 0; i < N; i++) {
		assert(!pthread_join(threads[i], NULL));
		if (rc[i] == -EBUSY)
			continue;
		assert(rc[i] == (reject_queue ? -EIO : 0));
		winners++;
	}
	assert(!pthread_barrier_destroy(&barrier));
	assert(winners == 1 && queues == 1 && !calls);
	if (!reject_queue) {
		assert(pending == &op8_work);
		now += 10000000;
		busy("op8-bb3-v1 running 0 0\n");
		assert(op8_start_deadline == now + 240000000);
		pending->func(pending);
	} else {
		assert(!pending);
	}
	busy(terminal);
	assert(queues == 1 && calls == !reject_queue);
}

/* A fresh process per terminal state. There is no reset hook in the driver. */
static void scenario(bool fail_queue, int err, bool held, const char *terminal)
{
	int code;
	pid_t pid = fork();

	assert(pid >= 0);
	if (pid == 0) {
		alarm(10);
		reject_queue = fail_queue;
		result = err;
		retain = held;
		race(terminal);
		_exit(0);
	}
	assert(waitpid(pid, &code, 0) == pid);
	assert(WIFEXITED(code) && WEXITSTATUS(code) == 0);
}

int main(void)
{
	refusals();
	scenario(false, 0, false, "op8-bb3-v1 success 0 0\n");
	scenario(false, -ENODEV, false, "op8-bb3-v1 failed -19 0\n");
	scenario(false, -ETIMEDOUT, true, "op8-bb3-v1 retained -110 1\n");
	scenario(true, 0, false, "op8-bb3-v1 failed -5 0\n");
	puts("one-shot trigger checks passed");
	return 0;
}

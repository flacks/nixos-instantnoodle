/* SPDX-License-Identifier: GPL-2.0-only */
/* Only the hardware, locks, notification list and scheduler are substitutes. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum mhi_pm_state {
	MHI_PM_DISABLE = 1,
	MHI_PM_M0 = 4,
	MHI_PM_M2 = 8,
	MHI_PM_M3 = 32,
	MHI_PM_M3_EXIT = 64,
	MHI_PM_SYS_ERR_DETECT = 256,
};
enum mhi_state { MHI_STATE_M0 = 2, MHI_STATE_M2 = 4, MHI_STATE_M3 = 5, MHI_STATE_MAX = 256 };
struct device { int unused; };
struct mhi_device { struct device dev; };
struct mhi_chan { int node, mutex; struct mhi_device *mhi_dev; };
struct mhi_resume_snapshot { int stage; };
struct mhi_controller {
	struct mhi_device *mhi_dev;
	enum mhi_pm_state pm_state;
	int dev_state, hardware_state, pm_lock, timeout_ms, state_event, lpm_chans;
	bool resume_wake_vote;
	bool embedded_sbl;
	void (*wake_get)(struct mhi_controller *, bool);
	void (*wake_put)(struct mhi_controller *, bool);
};

static int lock_mode, held, wake_gets, wake_puts, requests, waits;
static bool bad_transition, require_hold, timed_out, wait_error, complete_m2;
static bool trace_enabled;
static int trace_calls, state_reads;
/* TRACE CAPABILITY */

#define dev_dbg(dev, ...) ((void)(dev))
#define dev_warn(dev, ...) ((void)(dev))
#define dev_info(dev, ...) ((void)(dev))
#define dev_err(dev, ...) ((void)(dev))
#define MHI_PM_IN_ERROR_STATE(state) ((state) >= MHI_PM_SYS_ERR_DETECT)
#define list_for_each_entry_safe(itr, tmp, list, node) \
	for ((itr) = NULL, (tmp) = NULL; (itr); (itr) = (tmp))
#define mutex_lock(lock) ((void)(lock))
#define mutex_unlock(lock) ((void)(lock))
#define MHI_CB_LPM_EXIT 1
#define mhi_notify(dev, event) ((void)(dev), (void)(event))
#define msecs_to_jiffies(ms) (ms)

static void write_lock_irq(int *lock)
{
	(void)lock;
	assert(!lock_mode);
	lock_mode = 1;
}
static void write_unlock_irq(int *lock)
{
	(void)lock;
	assert(lock_mode == 1);
	lock_mode = 0;
}
static void read_lock_bh(int *lock)
{
	(void)lock;
	assert(!lock_mode);
	lock_mode = 2;
}
static void read_unlock_bh(int *lock)
{
	(void)lock;
	assert(lock_mode == 2);
	lock_mode = 0;
}
#define read_lock_irqsave(lock, flags) \
	do { (void)(lock); assert(!lock_mode); (flags) = 1; lock_mode = 3; } while (0)
#define read_unlock_irqrestore(lock, flags) \
	do { (void)(lock); assert(lock_mode == 3 && (flags) == 1); lock_mode = 0; } while (0)
static bool trace_mhi_resume_snapshot_enabled(void) { return trace_enabled; }
static bool mhi_resume_snapshot_locked(struct mhi_controller *cntrl,
				       struct mhi_resume_snapshot *snapshot,
				       int stage, int result)
{
	(void)result;
	assert(lock_mode == (stage ? 3 : 1));
	if (!cntrl->embedded_sbl || !trace_enabled)
		return false;
	snapshot->stage = stage;
	return true;
}
static void trace_mhi_resume_snapshot(struct mhi_controller *cntrl,
				      const struct mhi_resume_snapshot *snapshot)
{
	(void)cntrl;
	assert(!lock_mode && (!require_hold || held == 1));
	assert(snapshot->stage == trace_calls % 2);
	trace_calls++;
}
static void wake_get(struct mhi_controller *cntrl, bool force)
{
	assert(lock_mode == 1 && cntrl->pm_state == MHI_PM_M3_EXIT && force);
	wake_gets++;
	held++;
}
static void wake_put(struct mhi_controller *cntrl, bool override)
{
	(void)cntrl;
	assert(lock_mode == 2 && !override && held == 1);
	wake_puts++;
	held--;
}
static enum mhi_state mhi_get_mhi_state(struct mhi_controller *cntrl)
{
	state_reads++;
	return cntrl->hardware_state;
}
static enum mhi_pm_state mhi_tryset_pm_state(struct mhi_controller *cntrl,
					   enum mhi_pm_state state)
{
	assert(lock_mode == 1 && state == MHI_PM_M3_EXIT);
	if (!bad_transition)
		cntrl->pm_state = state;
	return cntrl->pm_state;
}
static void mhi_set_mhi_state(struct mhi_controller *cntrl, int state)
{
	assert(lock_mode == 1 && cntrl->pm_state == MHI_PM_M3_EXIT);
	assert(state == MHI_STATE_M0);
	if (require_hold && held != 1) {
		fprintf(stderr, "FAIL: modem M0 request issued without a device-wake hold\n");
		exit(1);
	}
	requests++;
}
static void wait_for_event(struct mhi_controller *cntrl)
{
	assert(!lock_mode && requests > 0);
	assert(!require_hold || held == 1);
	waits++;
	if (wait_error)
		cntrl->pm_state = MHI_PM_SYS_ERR_DETECT;
	else if (!timed_out) {
		cntrl->dev_state = complete_m2 ? MHI_STATE_M2 : MHI_STATE_M0;
		cntrl->pm_state = complete_m2 ? MHI_PM_M2 : MHI_PM_M0;
	}
}
#define wait_event_timeout(queue, condition, timeout) \
	({ (void)(queue); (void)(timeout); wait_for_event(mhi_cntrl); (condition) ? 1 : 0; })

/* REAL RESUME */

int main(int argc, char **argv)
{
	struct mhi_device dev = { 0 };
	struct mhi_controller cntrl = {
		.mhi_dev = &dev, .pm_state = MHI_PM_M3,
		.dev_state = MHI_STATE_M3, .hardware_state = MHI_STATE_M3,
		.wake_get = wake_get, .wake_put = wake_put, .timeout_ms = 20000,
	};
	const char *name;
	bool force, early, inaccessible;
	int ret, expected, cycles;

	assert(argc == 2);
	name = argv[1];
	cntrl.resume_wake_vote = strncmp(name, "generic-", 8) != 0;
	cntrl.embedded_sbl = cntrl.resume_wake_vote;
	trace_enabled = strstr(name, "trace") != NULL;
	require_hold = cntrl.resume_wake_vote;
	timed_out = strstr(name, "timeout") != NULL;
	wait_error = !strcmp(name, "modem-error") || !strcmp(name, "generic-error");
	complete_m2 = strstr(name, "-m2") != NULL;
	force = strstr(name, "force") != NULL;
	inaccessible = !strncmp(name, "inaccessible", 12);
	bad_transition = !strcmp(name, "invalid-transition");
	if (!strcmp(name, "disabled"))
		cntrl.pm_state = MHI_PM_DISABLE;
	if (!strcmp(name, "initial-error"))
		cntrl.pm_state = MHI_PM_SYS_ERR_DETECT;
	if (!strcmp(name, "non-m3") || force)
		cntrl.hardware_state = MHI_STATE_M0;
	if (inaccessible)
		cntrl.hardware_state = MHI_STATE_MAX;
	early = !strcmp(name, "disabled") || !strcmp(name, "initial-error") ||
		!strcmp(name, "non-m3") || bad_transition || inaccessible;
	expected = timed_out || wait_error || !strcmp(name, "initial-error") || bad_transition || inaccessible ? -EIO : 0;
	if (!strcmp(name, "non-m3"))
		expected = -EINVAL;
	cycles = !strcmp(name, "repeat") ? 2 : 1;
	for (int i = 0; i < cycles; i++) {
		ret = __mhi_pm_resume(&cntrl, force);
		assert(state_reads == ((!strcmp(name, "disabled") || !strcmp(name, "initial-error")) ? 0 : i + 1));
		assert(ret == expected && !lock_mode && !held);
		assert(wake_gets == wake_puts);
		assert(wake_gets == (cntrl.resume_wake_vote && !early ? i + 1 : 0));
		assert(requests == (!early ? i + 1 : 0));
		assert(waits == requests);
		assert(trace_calls == (HAVE_RESUME_TRACE && trace_enabled &&
			cntrl.embedded_sbl && !early ? (i + 1) * 2 : 0));
		cntrl.pm_state = MHI_PM_M3;
		cntrl.dev_state = cntrl.hardware_state = MHI_STATE_M3;
	}
	printf("PASS: %s\n", name);
	return 0;
}

// SPDX-License-Identifier: GPL-2.0
/* One process per boot. No test-only back door to reset a terminal state. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <unistd.h>

#define BIT(n) (1U << (n))
#define IS_ERR_OR_NULL(p) (!(p) || (uintptr_t)(p) >= (uintptr_t)-4095)
#define __used __attribute__((used))
#define DEFINE_MUTEX(name) struct mutex name
#define DECLARE_COMPLETION(name) struct completion name

typedef int64_t ktime_t;
typedef uint32_t u32;
#ifndef OP8_TEST_PLATFORM
struct device { int id; };
#endif
struct op8_pmic { bool open; };
struct regulator { bool voted; };
struct clk_hw { bool prepared; };
struct clk {
	const char *name;
	unsigned long rate;
	struct clk *parent;
	struct clk_hw *hw;
};
struct clk_rpmh {
	struct clk_hw hw;
	const char *res_name;
	u32 div, res_addr, res_on_val, valid_state_mask;
	u32 state, aggr_state, last_sent_aggr_state;
	struct device *dev;
	struct clk_rpmh *peer;
};
struct completion { bool done; };
struct mutex { bool locked; };
enum { RPMH_SLEEP_STATE, RPMH_WAKE_ONLY_STATE, RPMH_ACTIVE_ONLY_STATE };
struct tcs_cmd { u32 addr, data, wait; };

#ifndef OP8_TEST_PLATFORM
static struct device provider;
#endif
static struct clk_rpmh regular, ao;
static struct clk_hw xo_hw;
static struct clk xo = { "xo_board", 38400000, NULL, &xo_hw };
static struct clk child = { "ln_bb_clk3_ao", 19200000, &xo, &ao.hw };
static struct regulator rail;
static ktime_t now;

static bool mutex_trylock(struct mutex *m)
{
	if (m->locked)
		return false;
	m->locked = true;
	return true;
}

static void mutex_unlock(struct mutex *m)
{
	assert(m->locked);
	m->locked = false;
}

static struct clk_hw *__clk_get_hw(struct clk *c) { return c->hw; }
static struct clk *clk_get_parent(struct clk *c) { return c->parent; }
static const char *__clk_get_name(struct clk *c) { return c->name; }
static unsigned long clk_get_rate(struct clk *c) { return c->rate; }
static ktime_t ktime_get_boottime(void) { return now; }
static ktime_t ktime_get(void) { return now; }
static ktime_t ktime_add_ms(ktime_t t, unsigned int ms) { return t + ms * 1000; }
static bool ktime_before(ktime_t a, ktime_t b) { return a < b; }
static unsigned long msecs_to_jiffies(unsigned int ms) { return ms; }

static DEFINE_MUTEX(rpmh_clk_lock);
static bool clk_hw_is_prepared(struct clk_hw *hw) { return hw->prepared; }
static void mutex_lock(struct mutex *m) { assert(mutex_trylock(m)); }

static int op8_pmic_open(struct op8_pmic *p);
static int op8_pmic_confirm(struct op8_pmic *p, bool active);
static void op8_pmic_close(struct op8_pmic *p);
static int clk_prepare_enable(struct clk *c);
static void clk_disable_unprepare(struct clk *c);
static int regulator_is_enabled(struct regulator *r);
static int regulator_get_voltage(struct regulator *r);
static int regulator_enable(struct regulator *r);
static int regulator_disable(struct regulator *r);
static int rpmh_try_write_active(const struct device *dev,
				 const struct tcs_cmd *cmd, struct completion *done);
static unsigned long wait_for_completion_timeout(struct completion *done,
						unsigned long ticks);
static void msleep(unsigned int ms);

#include "owner.h"

/* Each token denotes an attempted operation, even when it fails. */
enum fault {
	NONE, NO_PARENT, BAD_RATE, BAD_PEER, BAD_MASK, BAD_ADDR, WRONG_CHILD,
	BUSY_PEER, BUSY_ACTIVE, PRIOR_VOTE, LOW, SHORT, OPEN, PREPARE, ENABLE,
	ON_BUSY, OFF_BUSY, ON_LOST, OFF_LOST, ON_LATE, OFF_LATE, ON_SLOW, OFF_SLOW,
	ON_BAD, OFF_BAD, DISABLE, DROPPED, IMMEDIATE,
};
static enum fault fault;
static char trace[64];
static unsigned int pos;
static bool opened, retained;
static bool *owned = &retained;
static void (*on_event)(char);
static bool lost_power;
static struct completion *outstanding;

static void event(char c)
{
	assert(op8_session.locked && !rpmh_clk_lock.locked);
	assert(pos + 1 < sizeof(trace));
	trace[pos++] = c;
	if (on_event)
		on_event(c);
}

static int op8_pmic_open(struct op8_pmic *p)
{
	event('P');
	assert(!p->open && !opened);
	if (fault == OPEN)
		return -ENXIO;
	p->open = opened = true;
	return 0;
}

static void op8_pmic_close(struct op8_pmic *p)
{
	event('Q');
	assert(p->open && opened);
	p->open = opened = false;
}

static int clk_prepare_enable(struct clk *c)
{
	event('C');
	assert(c == &xo && !xo_hw.prepared && opened);
	if (fault == PREPARE)
		return -EIO;
	xo_hw.prepared = true;
	return 0;
}

static void clk_disable_unprepare(struct clk *c)
{
	event('X');
	assert(c == &xo && xo_hw.prepared && !rail.voted && !outstanding);
	xo_hw.prepared = false;
}

static int regulator_is_enabled(struct regulator *r)
{
	assert(r == &rail);
	return fault == LOW || lost_power ? -EIO : 1;
}

static int regulator_get_voltage(struct regulator *r)
{
	assert(r == &rail);
	return r->voted && fault == SHORT ? 1700000 : 1800000;
}

static int regulator_enable(struct regulator *r)
{
	event('L');
	assert(r == &rail && !r->voted && xo_hw.prepared && opened);
	if (fault == ENABLE)
		return -EAGAIN;
	r->voted = true;
	return 0;
}

static int regulator_disable(struct regulator *r)
{
	event('D');
	assert(!strcmp(trace, "PCL+WA*-RID"));
	assert(r == &rail && r->voted && *owned && xo_hw.prepared && !outstanding);
	if (fault == DISABLE)
		return -EIO;
	r->voted = false;
	/* An error may arrive after the core has consumed our reference. */
	return fault == DROPPED ? -EIO : 0;
}

static int rpmh_try_write_active(const struct device *dev,
				 const struct tcs_cmd *cmd, struct completion *done)
{
	bool on = cmd->data;

	event(on ? '+' : '-');
	assert(rail.voted && *owned && xo_hw.prepared && opened);
	assert(dev == &provider && cmd->addr == 0x42904 && cmd->data <= 1);
	assert(done == (on ? &op8_on : &op8_off) && !done->done && !outstanding);
	if (fault == (on ? ON_BUSY : OFF_BUSY))
		return -EBUSY;
	if (fault == (on ? ON_SLOW : OFF_SLOW))
		now += 20000;
	outstanding = done;
	if (fault == IMMEDIATE)
		done->done = true;
	return 0;
}

static unsigned long wait_for_completion_timeout(struct completion *done,
						unsigned long ticks)
{
	bool on = done == &op8_on;

	event(on ? 'W' : 'R');
	assert(done == outstanding && ticks == 20);
	if (fault == (on ? ON_LOST : OFF_LOST)) {
		now += ticks * 1000;
		return 0;
	}
	if (fault == (on ? ON_LATE : OFF_LATE))
		now += 20000;
	else if (!done->done)
		now += 196;
	done->done = false;
	outstanding = NULL;
	return 1;
}

static int op8_pmic_confirm(struct op8_pmic *p, bool active)
{
	event(active ? 'A' : 'I');
	assert(p->open && !outstanding && rail.voted && *owned && xo_hw.prepared);
	return fault == (active ? ON_BAD : OFF_BAD) ? -EIO : 0;
}

static void msleep(unsigned int ms)
{
	event('*');
	assert(ms == 100 && rail.voted && *owned && xo_hw.prepared);
	assert(op8_bb3_check(&child, &rail, owned) == -EBUSY && *owned);
	now += ms * 1000;
}

static void bind_clocks(void)
{
	struct clk_rpmh unrelated = {};

	op8_start_deadline = 250000;

	ao = (struct clk_rpmh){
		.res_name = "lnbclka3", .div = 2, .res_addr = 0x42904, .res_on_val = 1,
		.valid_state_mask = BIT(RPMH_ACTIVE_ONLY_STATE) | BIT(RPMH_WAKE_ONLY_STATE),
		.dev = &provider, .peer = &regular,
	};
	regular = ao;
	regular.peer = &ao;
	regular.valid_state_mask |= BIT(RPMH_SLEEP_STATE);
	op8_ao = &ao;
	op8_regular = &regular;
	assert(op8_reserved(&ao) && op8_reserved(&regular) && !op8_reserved(&unrelated));
}

static void run(enum fault f, int expected, bool hold, const char *events)
{
	fault = f;
	bind_clocks();
	switch (fault) {
	case NO_PARENT: child.parent = NULL; break;
	case BAD_RATE: xo.rate--; break;
	case BAD_PEER: regular.peer = NULL; break;
	case BAD_MASK: regular.valid_state_mask = ao.valid_state_mask; break;
	case BAD_ADDR: ao.res_addr++; break;
	case WRONG_CHILD: child.hw = &regular.hw; break;
	case BUSY_PEER: regular.hw.prepared = true; break;
	case BUSY_ACTIVE: ao.hw.prepared = true; break;
	case PRIOR_VOTE: ao.last_sent_aggr_state = 1; break;
	default: break;
	}
	assert(op8_bb3_check(NULL, &rail, &retained) == -EINVAL);
	assert(op8_bb3_check(&child, NULL, &retained) == -EINVAL);
	assert(op8_bb3_check(&child, &rail, NULL) == -EINVAL);
	assert(op8_bb3_check(&child, &rail, &retained) == expected);
	assert(!op8_session.locked && !rpmh_clk_lock.locked && !opened);
	assert(retained == hold && xo_hw.prepared == hold);
	assert(rail.voted == (hold && f != DROPPED));
	if (outstanding) {
		/* Late IRQ must have permanent storage and cannot license a retry. */
		assert(hold);
		outstanding->done = true;
	}
	assert(op8_bb3_check(&child, &rail, &retained) == -EBUSY);
	assert(retained == hold && !op8_session.locked && !strcmp(trace, events));
}

static void check(enum fault f, int expected, bool hold, const char *events)
{
	int status;
	pid_t child_pid = fork();

	assert(child_pid >= 0);
	if (!child_pid) {
		run(f, expected, hold, events);
		_exit(0);
	}
	assert(waitpid(child_pid, &status, 0) == child_pid);
	assert(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(void)
{
	check(NONE, 0, false, "PCL+WA*-RIDXQ");
	check(IMMEDIATE, 0, false, "PCL+WA*-RIDXQ");
	for (enum fault f = NO_PARENT; f <= LOW; f++)
		check(f, -ENODEV, false, "");
	check(OPEN, -ENXIO, false, "P");
	check(PREPARE, -EIO, false, "PCQ");
	check(ENABLE, -EAGAIN, false, "PCLXQ");
	check(SHORT, -EIO, true, "PCLQ");
	check(ON_BUSY, -EBUSY, true, "PCL+Q");
	check(OFF_BUSY, -EBUSY, true, "PCL+WA*-Q");
	check(ON_LOST, -ETIMEDOUT, true, "PCL+WQ");
	check(OFF_LOST, -ETIMEDOUT, true, "PCL+WA*-RQ");
	check(ON_LATE, -ETIMEDOUT, true, "PCL+WQ");
	check(OFF_LATE, -ETIMEDOUT, true, "PCL+WA*-RQ");
	check(ON_SLOW, -ETIMEDOUT, true, "PCL+Q");
	check(OFF_SLOW, -ETIMEDOUT, true, "PCL+WA*-Q");
	check(ON_BAD, -EIO, true, "PCL+WAQ");
	check(OFF_BAD, -EIO, true, "PCL+WA*-RIQ");
	check(DISABLE, -EIO, true, "PCL+WA*-RIDQ");
	check(DROPPED, -EIO, true, "PCL+WA*-RIDQ");
	puts("BB3 ownership, delayed IRQs, PMIC confirmation and release tests passed");
	return 0;
}

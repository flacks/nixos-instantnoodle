// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_RELEASE_OWNER_H
#define OP8_NFC_RELEASE_OWNER_H

#ifdef __KERNEL__
#include <linux/clk.h>
#include <linux/completion.h>
#include <linux/regulator/consumer.h>
#include "pmic.h"
#endif

/*
 * Temporary diagnostic in clk-rpmh.c. Reserve both aliases for the whole
 * boot. A CCF consumer could otherwise join an existing prepare count without
 * reaching the provider, and .unprepare cannot report a failed OFF request.
 */
static struct clk_rpmh *op8_regular, *op8_ao;
static DEFINE_MUTEX(op8_session);
static bool op8_spent;
static ktime_t op8_start_deadline;

static bool op8_expired(void)
{
	return !ktime_before(ktime_get_boottime(), op8_start_deadline);
}
static DECLARE_COMPLETION(op8_on);
static DECLARE_COMPLETION(op8_off);

/* Both registration and the CCF hooks hold rpmh_clk_lock. */
static bool op8_reserved(struct clk_rpmh *c)
{
	return c && (c == op8_regular || c == op8_ao);
}

static bool op8_leaf(struct clk_rpmh *c, struct clk_rpmh *peer, unsigned int mask)
{
	return c && c->dev && c->peer == peer && c->res_name &&
	       !strcmp(c->res_name, "lnbclka3") && c->res_addr == 0x42904 &&
	       c->div == 2 && c->res_on_val == 1 && c->valid_state_mask == mask &&
	       !c->state && !c->aggr_state && !c->last_sent_aggr_state;
}

static bool op8_pair(void)
{
	unsigned int mask = BIT(RPMH_WAKE_ONLY_STATE) | BIT(RPMH_ACTIVE_ONLY_STATE);

	return op8_ao != op8_regular &&
	       op8_leaf(op8_ao, op8_regular, mask) &&
	       op8_leaf(op8_regular, op8_ao, mask | BIT(RPMH_SLEEP_STATE)) &&
	       op8_regular->dev == op8_ao->dev;
}

static int op8_vote(struct op8_pmic *pmic, bool active)
{
	struct completion *done = active ? &op8_on : &op8_off;
	struct tcs_cmd cmd = { .addr = op8_ao->res_addr, .data = active };
	ktime_t deadline = ktime_add_ms(ktime_get(), 20);
	int ret;

	/* No clock framework or provider lock spans submission or waiting. */
	ret = rpmh_try_write_active(op8_ao->dev, &cmd, done);
	if (ret)
		return ret;
	if (!ktime_before(ktime_get(), deadline) ||
	    !wait_for_completion_timeout(done, msecs_to_jiffies(20)) ||
	    !ktime_before(ktime_get(), deadline))
		return -ETIMEDOUT;
	return op8_pmic_confirm(pmic, active);
}

/*
 * The caller in lifetime.h must pin
 * the provider and its parent, exclude suspend and retain a live USB user.
 * It owns a dedicated, topology-checked L12A handle with no votes of its
 * own. If retained is true it must keep that handle and all dependencies
 * alive until reboot, including on a late response. Never retry a vote.
 */
static int op8_bb3_check(struct clk *active, struct regulator *supply,
				bool *retained)
{
	struct op8_pmic pmic = {};
	struct clk *parent;
	bool valid;
	int ret;

	if (!retained || IS_ERR_OR_NULL(active) || IS_ERR_OR_NULL(supply))
		return -EINVAL;
	if (!mutex_trylock(&op8_session))
		return -EBUSY;
	ret = -EBUSY;
	if (op8_spent)
		goto out;
	op8_spent = true;
	*retained = false;
	mutex_lock(&rpmh_clk_lock);
	valid = op8_pair();
	mutex_unlock(&rpmh_clk_lock);
	ret = -ENODEV;
	if (!valid || __clk_get_hw(active) != &op8_ao->hw ||
	    strcmp(__clk_get_name(active), "ln_bb_clk3_ao") ||
	    clk_get_rate(active) != 19200000 ||
	    clk_hw_is_prepared(&op8_regular->hw) || clk_hw_is_prepared(&op8_ao->hw))
		goto out;
	parent = clk_get_parent(active);
	if (IS_ERR_OR_NULL(parent) || strcmp(__clk_get_name(parent), "xo_board") ||
	    clk_get_rate(parent) != 38400000 ||
	    regulator_is_enabled(supply) != 1 || regulator_get_voltage(supply) != 1800000)
		goto out;
	ret = op8_pmic_open(&pmic);
	if (ret)
		goto out;
	ret = clk_prepare_enable(parent);
	if (ret)
		goto close;
	if (op8_expired()) {
		ret = -ETIMEDOUT;
		goto drop_parent;
	}
	ret = regulator_enable(supply);
	if (ret)
		goto drop_parent;
	*retained = true;
	ret = -EIO;
	if (regulator_is_enabled(supply) != 1 || regulator_get_voltage(supply) != 1800000)
		goto close;
	/* Once admitted, never use this deadline to skip the off path. */
	if (op8_expired()) {
		ret = -ETIMEDOUT;
		goto close;
	}
	ret = op8_vote(&pmic, true);
	if (ret)
		goto close;
	msleep(100);
	ret = op8_vote(&pmic, false);
	if (ret)
		goto close;
	ret = regulator_disable(supply);
	if (ret)
		goto close;
	*retained = false;
drop_parent:
	clk_disable_unprepare(parent);
close:
	op8_pmic_close(&pmic);
out:
	mutex_unlock(&op8_session);
	return ret;
}
#endif

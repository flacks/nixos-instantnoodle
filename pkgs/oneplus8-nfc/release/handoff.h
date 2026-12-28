// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_HANDOFF_H
#define OP8_NFC_HANDOFF_H

#ifdef __KERNEL__
#include <linux/pm_runtime.h>
#endif

/*
 * Offline exercise in regulator/core.c, separate from the BB3 worker.
 * One serialized owner keeps the validated board, bound devices and its
 * private vdda18 handle alive. Never change these pointers between steps.
 * Each step needs independent proof of BB3 idle. No clock operations here.
 */
enum op8_action { OP8_TAKE, OP8_OBSERVE, OP8_RETURN };
enum op8_stage { OP8_NEW, OP8_SHARED, OP8_SOLE, OP8_DONE, OP8_ABORTED, OP8_RETAIN };

struct op8_handoff {
	struct regulator *vote;
	struct device *consumer, *phy, *usb;
	struct device_node *ldo;
	ktime_t deadline;
	enum op8_stage stage;
};

/*
 * Only the count-only branches of the pinned regulator core are safe here.
 * They cannot recurse, touch a parent, rebalance voltage or update load.
 * Require the actual PHY handle, including when it has zero references.
 * Open counts, cached status and the PMIC ready bit cannot identify it.
 */
static bool op8_pair_matches(struct op8_handoff *s, bool owned, bool active)
{
	struct regulator_dev *r = s->vote->rdev;
	struct regulator *p;
	bool seen = false, peer = false;

	if (r->dev.of_node != s->ldo || !r->constraints ||
	    r->constraints->always_on || r->constraints->min_uV != 1800000 ||
	    r->constraints->max_uV != 1800000 ||
	    r->coupling_desc.n_coupled != 1 || !r->supply ||
	    r->use_count != (unsigned int)owned + active)
		return false;

	list_for_each_entry(p, &r->consumer_list, list) {
		if (p->rdev != r || p->uA_load || p->deferred_disables ||
		    p->always_on || p->bypass || !p->supply_name)
			return false;
		if (p == s->vote && !seen && p->dev == s->consumer &&
		    !strcmp(p->supply_name, "op8-nfc-handoff-vdda18") &&
		    p->enable_count == owned)
			seen = true;
		else if (p != s->vote && !peer && p->dev == s->phy &&
			 !strcmp(p->supply_name, "88e3000.phy-vdda18") &&
			 p->enable_count == active)
			peer = true;
		else
			return false;
	}
	return seen && peer;
}

/* Check the unplugged controller under its PM lock. Each edge requires
 * the original 'on' policy and our transient PM reference. The middle
 * sample requires quiet suspension with no users or queued resume.
 */
static int op8_usb_state(struct device *usb, bool active)
{
	struct dev_pm_info *pm = &usb->power;
	unsigned long flags;
	bool match;

	if (!spin_trylock_irqsave(&pm->lock, flags))
		return -EBUSY;
	match = !pm->runtime_error && !pm->request_pending && !pm->deferred_resume &&
		!pm->idle_notification && !atomic_read(&pm->child_count) &&
		atomic_read(&pm->usage_count) == (active ? 2 : 0) &&
		(active ? (!pm->runtime_auto && pm_runtime_enabled(usb) && pm_runtime_active(usb))
			: (pm->runtime_auto && pm_runtime_suspended(usb)));
	spin_unlock_irqrestore(&pm->lock, flags);
	return match ? 0 : -EAGAIN;
}

static int op8_observe_sole(struct op8_handoff *s)
{
	if (!op8_pair_matches(s, true, false))
		return -EAGAIN;
	if (!ktime_before(ktime_get_boottime(), s->deadline))
		return -ETIMEDOUT;
	s->stage = OP8_SOLE;
	return 0;
}

static int op8_transfer(struct op8_handoff *s, bool take)
{
	int ret;

	if (!op8_pair_matches(s, !take, true))
		return -EAGAIN;
	if (take && !ktime_before(ktime_get_boottime(), s->deadline))
		return -ETIMEDOUT;

	ret = take ? _regulator_enable(s->vote) : _regulator_disable(s->vote);
	if (ret || !op8_pair_matches(s, take, true)) {
		/* Unexpected core outcome. Never repeat an ambiguous edge. */
		s->stage = OP8_RETAIN;
		return -EIO;
	}
	if (take) {
		s->stage = OP8_SHARED;
		return 0;
	}

	/* Cleanup remains possible even if the sample was skipped or late. */
	if (!ktime_before(ktime_get_boottime(), s->deadline))
		ret = -ETIMEDOUT;
	else if (s->stage != OP8_SOLE)
		ret = -ECANCELED;
	s->stage = ret ? OP8_ABORTED : OP8_DONE;
	return ret;
}

/*
 * Single attempt per call. No wait for runtime resume, no dependency graph
 * lock, no device lock across steps. The single WW lock is never nested.
 * An unsuccessful return with SHARED or SOLE still owns the reference.
 */
static noinline __used int op8_handoff_step(struct op8_handoff *s,
					   enum op8_action action, bool bb3_off)
{
	struct regulator_dev *r;
	int ret = -EBUSY;

	if (!s || IS_ERR_OR_NULL(s->vote) || !s->vote->rdev ||
	    IS_ERR_OR_NULL(s->consumer) || IS_ERR_OR_NULL(s->phy) ||
	    IS_ERR_OR_NULL(s->usb) || !s->ldo || s->consumer == s->phy)
		return -EINVAL;
	if (!((action == OP8_TAKE && s->stage == OP8_NEW) ||
	      (action == OP8_OBSERVE && s->stage == OP8_SHARED) ||
	      (action == OP8_RETURN && (s->stage == OP8_SHARED || s->stage == OP8_SOLE))))
		return -EINVAL;
	if (action != OP8_RETURN && !ktime_before(ktime_get_boottime(), s->deadline))
		return -ETIMEDOUT;
	if (!bb3_off) {
		ret = -EPERM;
		goto finish;
	}
	if (action != OP8_OBSERVE && pm_runtime_get_if_in_use(s->usb) != 1) {
		ret = -EAGAIN;
		goto finish;
	}

	r = s->vote->rdev;
	if (ww_mutex_trylock(&r->mutex, NULL)) {
		ret = op8_usb_state(s->usb, action != OP8_OBSERVE);
		if (!ret)
			ret = action == OP8_OBSERVE ? op8_observe_sole(s) :
				op8_transfer(s, action == OP8_TAKE);
		ww_mutex_unlock(&r->mutex);
	}
	if (action != OP8_OBSERVE)
		pm_runtime_put(s->usb);
finish:
	/* The owner must issue RETURN even after expiry. A failed final
	 * attempt retains dependencies until reboot. Never poll indefinitely.
	 */
	if (action == OP8_RETURN && (s->stage == OP8_SHARED || s->stage == OP8_SOLE) &&
	    !ktime_before(ktime_get_boottime(), s->deadline)) {
		s->stage = OP8_RETAIN;
		return -ETIMEDOUT;
	}
	return ret;
}

#endif

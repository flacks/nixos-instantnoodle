/* SPDX-License-Identifier: GPL-2.0-only */
/* Hardware substitutes; the device context and both PM callbacks are real. */
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

#define __maybe_unused
#define READ_ONCE(x) (x)
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define dev_err(...) ((void)0)
#define dev_get_drvdata(d) ((d)->data)
#define CHECK(test) do { if (!(test)) { \
	fprintf(stderr, "FAIL line %d: %s\n", __LINE__, #test); return 1; \
} } while (0)

enum mhi_state { MHI_STATE_M0 = 2, MHI_STATE_M3 = 5, MHI_STATE_M3_FAST = 6, MHI_STATE_SYS_ERR = 255 };
struct qrtr_endpoint { int unused; };
struct mhi_controller { enum mhi_state state, dev_state; };
struct device { void *data; };
struct mhi_device {
	struct device dev;
	struct mhi_controller *mhi_cntrl;
	bool prepared;
	int prepares, unprepares, queues, queued_buffers;
	int prepare_error, queue_error;
};

/* REAL DEVICE CONTEXT */

static enum mhi_state mhi_get_mhi_state(struct mhi_controller *c)
{
	return c->state;
}

static void mhi_unprepare_from_transfer(struct mhi_device *d)
{
	d->unprepares++;
	d->prepared = false;
	d->queued_buffers = 0;
}

static int mhi_prepare_for_transfer(struct mhi_device *d)
{
	d->prepares++;
	/* Actual MHI START rejects an already enabled channel. */
	if (d->prepared)
		return -EINVAL;
	if (d->prepare_error)
		return d->prepare_error;
	d->prepared = true;
	return 0;
}

static int qcom_mhi_qrtr_queue_dl_buffers(struct mhi_device *d)
{
	d->queues++;
	/* A queue failure can occur after earlier buffers were queued. */
	d->queued_buffers++;
	return d->queue_error;
}

/* REAL PM CALLBACKS */

struct fixture {
	struct mhi_controller controller;
	struct mhi_device mhi;
	struct qrtr_mhi_dev qrtr;
};

static void setup(struct fixture *f)
{
	memset(f, 0, sizeof(*f));
	f->controller.state = MHI_STATE_M0;
	f->mhi.mhi_cntrl = &f->controller;
	f->mhi.dev.data = &f->qrtr;
	f->mhi.prepared = true; /* Successful probe has prepared the channels. */
	f->qrtr.mhi_dev = &f->mhi;
	f->qrtr.dev = &f->mhi.dev;
}

static int cycle(struct fixture *f, bool retained, enum mhi_state after)
{
	int prepares = f->mhi.prepares, unprepares = f->mhi.unprepares;
	int queues = f->mhi.queues;

	f->controller.state = retained ? MHI_STATE_M3 : MHI_STATE_M0;
	CHECK(qcom_mhi_qrtr_pm_suspend_late(&f->mhi.dev) == 0);
	f->controller.state = after;
	CHECK(qcom_mhi_qrtr_pm_resume_early(&f->mhi.dev) == 0);
	CHECK(f->mhi.prepared);
	CHECK(f->mhi.prepares == prepares + !retained);
	CHECK(f->mhi.unprepares == unprepares + !retained);
	CHECK(f->mhi.queues == queues + !retained);
	/* A duplicate resume must not allocate or queue a second time. */
	CHECK(qcom_mhi_qrtr_pm_resume_early(&f->mhi.dev) == 0);
	CHECK(f->mhi.prepares == prepares + !retained);
	CHECK(f->mhi.queues == queues + !retained);
	return 0;
}

int main(int argc, char **argv)
{
	struct fixture f, other;
	const char *name;

	CHECK(argc == 2);
	name = argv[1];
	setup(&f);
	if (!strcmp(name, "fast-retained")) {
		f.controller.dev_state = MHI_STATE_M3_FAST;
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&f.mhi.dev) == 0);
		CHECK(f.mhi.prepared && !f.mhi.unprepares && !f.qrtr.needs_prepare);
		f.controller.dev_state = MHI_STATE_M0;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == 0);
		CHECK(!f.mhi.prepares && !f.mhi.queues);
	} else if (!strcmp(name, "retained-m3")) {
		CHECK(!cycle(&f, true, MHI_STATE_M3));
	} else if (!strcmp(name, "retained-m0")) {
		CHECK(!cycle(&f, true, MHI_STATE_M0));
	} else if (!strcmp(name, "retained-inaccessible")) {
		CHECK(!cycle(&f, true, MHI_STATE_SYS_ERR));
	} else if (!strcmp(name, "stopped-m0")) {
		CHECK(!cycle(&f, false, MHI_STATE_M0));
	} else if (!strcmp(name, "stopped-m3")) {
		CHECK(!cycle(&f, false, MHI_STATE_M3));
	} else if (!strcmp(name, "prepare-failure-retry")) {
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&f.mhi.dev) == 0);
		f.mhi.prepare_error = -EIO;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == -EIO);
		CHECK(!f.mhi.prepared && f.mhi.queues == 0);
		f.controller.state = MHI_STATE_M3;
		/* A subsequent suspend must preserve the outstanding preparation. */
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&f.mhi.dev) == 0);
		CHECK(f.mhi.unprepares == 1);
		f.mhi.prepare_error = 0;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == 0);
		CHECK(f.mhi.prepared && f.mhi.prepares == 2 && f.mhi.queues == 1);
	} else if (!strcmp(name, "queue-failure-retry")) {
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&f.mhi.dev) == 0);
		f.mhi.queue_error = -ENOMEM;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == -ENOMEM);
		CHECK(!f.mhi.prepared && f.mhi.queued_buffers == 0);
		CHECK(f.mhi.unprepares == 2);
		f.mhi.queue_error = 0;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == 0);
		CHECK(f.mhi.prepared && f.mhi.prepares == 2 && f.mhi.queues == 2);
	} else if (!strcmp(name, "repeated-cycles")) {
		for (int n = 0; n < 20; n++) {
			CHECK(!cycle(&f, true, MHI_STATE_M0));
			CHECK(!cycle(&f, false, MHI_STATE_M3));
		}
	} else if (!strcmp(name, "separate-devices")) {
		setup(&other);
		f.controller.state = MHI_STATE_M3;
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&f.mhi.dev) == 0);
		CHECK(qcom_mhi_qrtr_pm_suspend_late(&other.mhi.dev) == 0);
		f.controller.state = MHI_STATE_M0;
		CHECK(qcom_mhi_qrtr_pm_resume_early(&f.mhi.dev) == 0);
		CHECK(qcom_mhi_qrtr_pm_resume_early(&other.mhi.dev) == 0);
		CHECK(f.mhi.prepares == 0 && other.mhi.prepares == 1);
	} else {
		CHECK(false);
	}
	printf("PASS: %s\n", name);
	return 0;
}

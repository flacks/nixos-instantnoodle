/* SPDX-License-Identifier: GPL-2.0-only */
/* Hardware/scheduler substitutes; resume and poll ownership are real callbacks. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>

struct device { void *data; };
struct work_struct { int unused; };
struct delayed_work { bool pending; };
struct mhi_controller { struct device *cntrl_dev; int ee, pm_state; };
struct mhi_pci_dev_info { bool poll_events; };
struct mhi_pci_device {
	struct mhi_controller mhi_cntrl;
	const struct mhi_pci_dev_info *info;
	struct work_struct recovery_work;
	struct delayed_work poll_work;
	int health_check_timer;
	unsigned int poll_count;
	unsigned long status;
};
struct pci_dev { struct device dev; bool is_virtfn; };

#define __maybe_unused
#define container_of(p, type, member) \
	((type *)((char *)(p) - offsetof(type, member)))
#define to_pci_dev(p) container_of(p, struct pci_dev, dev)
#define dev_get_drvdata(p) ((p)->data)
#define dev_info(...) ((void)0)
#define dev_err(...) ((void)0)
#define MHI_PCI_DEV_STARTED 0
#define MHI_PCI_DEV_SUSPENDED 1
#define MHI_PCI_DEV_POLL_ENABLED 2
#define MHI_PCI_DEV_MISSION_QUEUED 3
#define MHI_EE_AMSS 2
#define MHI_PCI_POLL_INTERVAL_MS 50
#define HEALTH_CHECK_PERIOD 2
#define jiffies 1
#define msecs_to_jiffies(ms) (ms)
#define system_long_wq NULL

static bool link_enabled, master, wake_disabled, m0, lost_msi, fail_resume;
static bool inaccessible;
static int presence_checks;
static int enable_error, resume_calls, recovery_calls, timers, busy_marks;

static bool test_bit(int bit, const unsigned long *status)
{
	return *status & (1UL << bit);
}
static void clear_bit(int bit, unsigned long *status) { *status &= ~(1UL << bit); }
static bool test_and_clear_bit(int bit, unsigned long *status)
{
	bool previous = test_bit(bit, status);
	clear_bit(bit, status);
	return previous;
}
static bool test_and_set_bit(int bit, unsigned long *status)
{
	bool previous = test_bit(bit, status);
	*status |= 1UL << bit;
	return previous;
}
static int pci_enable_device(struct pci_dev *pdev)
{
	(void)pdev;
	link_enabled = !enable_error;
	return enable_error;
}
static bool pci_device_is_present(struct pci_dev *pdev)
{
	(void)pdev;
	assert(link_enabled);
	presence_checks++;
	return !inaccessible;
}
static void pci_set_master(struct pci_dev *pdev)
{
	(void)pdev;
	assert(link_enabled && !inaccessible);
	master = true;
}
static void pci_wake_from_d3(struct pci_dev *pdev, bool enabled)
{
	(void)pdev;
	assert(link_enabled && !enabled);
	wake_disabled = true;
}
static void schedule_delayed_work(struct delayed_work *work, int interval)
{
	assert(link_enabled && master && wake_disabled);
	assert(interval == MHI_PCI_POLL_INTERVAL_MS);
	work->pending = true;
}
static void cancel_delayed_work_sync(struct delayed_work *work)
{
	work->pending = false;
}
static int mhi_pm_resume(struct mhi_controller *cntrl)
{
	struct mhi_pci_device *mhi = container_of(cntrl, struct mhi_pci_device, mhi_cntrl);
	resume_calls++;
	assert(link_enabled && master && wake_disabled);
	/* Hardware queued M0, but MSI was lost. A scheduled poll delivers it. */
	if (!fail_resume && (!lost_msi ||
	    (mhi->poll_work.pending && test_bit(MHI_PCI_DEV_POLL_ENABLED, &mhi->status)))) {
		m0 = true;
		return 0;
	}
	return -EIO;
}
static void queue_work(void *queue, struct work_struct *work)
{
	struct mhi_pci_device *mhi = container_of(work, struct mhi_pci_device, recovery_work);
	(void)queue;
	/* No polling may race recovery's power-down/context destruction. */
	assert(!mhi->poll_work.pending);
	assert(!test_bit(MHI_PCI_DEV_POLL_ENABLED, &mhi->status));
	recovery_calls++;
}
static void mod_timer(int *timer, int expiry)
{
	(void)timer;
	assert(m0 && expiry == jiffies + HEALTH_CHECK_PERIOD);
	timers++;
}
static void pm_runtime_mark_last_busy(struct device *dev)
{
	(void)dev;
	busy_marks++;
}

/* RESUME CALLBACKS */

int main(int argc, char **argv)
{
	struct mhi_pci_dev_info info = { .poll_events = true };
	struct mhi_pci_device mhi = { .info = &info };
	struct pci_dev pci = { .dev.data = &mhi };
	const char *name;
	bool started, amss, suspended;
	int ret;

	assert(argc == 2);
	name = argv[1];
	started = strstr(name, "not-started") == NULL;
	amss = strstr(name, "bootstrap") == NULL;
	suspended = strcmp(name, "already-resumed") != 0;
	info.poll_events = strcmp(name, "generic") != 0;
	pci.is_virtfn = !strcmp(name, "virtual-function");
	mhi.mhi_cntrl.cntrl_dev = &pci.dev;
	mhi.mhi_cntrl.ee = amss ? MHI_EE_AMSS : 0;
	if (started)
		test_and_set_bit(MHI_PCI_DEV_STARTED, &mhi.status);
	if (suspended)
		test_and_set_bit(MHI_PCI_DEV_SUSPENDED, &mhi.status);
	inaccessible = !strncmp(name, "inaccessible-", 13);
	lost_msi = !strcmp(name, "lost-msi");
	fail_resume = !strcmp(name, "resume-failure");
	enable_error = !strcmp(name, "enable-failure") ? -EIO : 0;
	ret = mhi_pci_runtime_resume(&pci.dev);
	assert(ret == 0);
	assert(!test_bit(MHI_PCI_DEV_SUSPENDED, &mhi.status));
	if (lost_msi && !m0) {
		fprintf(stderr, "FAIL: pending M0 event could not progress during resume wait\n");
		return 1;
	}
	assert(recovery_calls == (fail_resume || enable_error || inaccessible));
	assert(resume_calls == (suspended && started && amss && !enable_error && !inaccessible));
	assert(mhi.poll_work.pending == (suspended && started && info.poll_events && !fail_resume && !enable_error && !inaccessible));
	assert(test_bit(MHI_PCI_DEV_POLL_ENABLED, &mhi.status) == mhi.poll_work.pending);
	assert(timers == (m0 && !pci.is_virtfn));
	assert(busy_marks == (suspended && ((started && amss) || enable_error || inaccessible)));
	assert(presence_checks <= (suspended && !enable_error));
	/* A duplicate resume must neither queue work nor reset polling ownership. */
	ret = mhi_pci_runtime_resume(&pci.dev);
	assert(ret == 0);
	assert(resume_calls == (suspended && started && amss && !enable_error && !inaccessible));
	assert(presence_checks <= (suspended && !enable_error));
	mhi_pci_poll_stop(&mhi);
	assert(!mhi.poll_work.pending);
	printf("PASS: %s\n", name);
	return 0;
}

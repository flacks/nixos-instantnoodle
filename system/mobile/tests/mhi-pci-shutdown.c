// SPDX-License-Identifier: GPL-2.0
/* Exercise the actual PCI removal callback with lifecycle and PM failures. */
#include <assert.h>
#include <stdbool.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define PCI_D0 0
#define PCI_D3hot 3
#define MHI_PCI_DEV_STARTED 0

struct mhi_controller {
	bool embedded_sbl;
};

struct mhi_pci_dev_info {
	bool embedded_sbl;
};

struct mhi_pci_device {
	struct mhi_controller mhi_cntrl;
	const struct mhi_pci_dev_info *info;
	unsigned long status;
	bool reset_on_remove;
	int health_check_timer;
	int recovery_work;
};

struct pci_dev {
	int dev;
	bool is_virtfn;
	int current_state;
	struct mhi_pci_device *data;
};

static const struct mhi_pci_dev_info mhi_embedded_sdx55_info = { true };
static const struct mhi_pci_dev_info other_info = { false };

enum operation { DOWN = 1, UNPREPARE, SOC_RESET, UNREGISTER, D3HOT };
static enum operation operations[8];
static unsigned int count;
static bool quiesced;
static int power_error, logged_error, logs;
static const char *logged_state;

static void record(enum operation operation)
{
	assert(count < sizeof(operations) / sizeof(operations[0]));
	operations[count++] = operation;
}

static struct mhi_pci_device *pci_get_drvdata(struct pci_dev *pdev)
{
	return pdev->data;
}

static void pm_runtime_forbid(void *dev) { }
static void pci_disable_sriov(struct pci_dev *pdev) { }
static void timer_delete_sync(void *timer) { }
static void cancel_work_sync(void *work) { }
static void mhi_pci_poll_stop(struct mhi_pci_device *pdev) { }
static bool pci_pme_capable(struct pci_dev *pdev, int state) { return false; }
static void pm_runtime_get_noresume(void *dev) { }

static bool test_and_clear_bit(int bit, unsigned long *bits)
{
	bool result = *bits & (1UL << bit);

	*bits &= ~(1UL << bit);
	return result;
}

static void mhi_power_down(struct mhi_controller *controller, bool graceful)
{
	assert(graceful);
	record(DOWN);
}

static void mhi_unprepare_after_power_down(struct mhi_controller *controller)
{
	record(UNPREPARE);
}

static void mhi_soc_reset(struct mhi_controller *controller)
{
	record(SOC_RESET);
}

static void mhi_unregister_controller(struct mhi_controller *controller)
{
	record(UNREGISTER);
	quiesced = true;
}

static int pci_set_power_state(struct pci_dev *pdev, int state)
{
	/* Host DMA resources must be quiesced before changing PCI state. */
	assert(quiesced && state == PCI_D3hot);
	record(D3HOT);
	if (!power_error)
		pdev->current_state = state;
	return power_error;
}

static const char *pci_power_name(int state)
{
	return state == PCI_D3hot ? "D3hot" : "D0";
}

static void dev_info(void *dev, const char *format, ...)
{
	va_list args;

	va_start(args, format);
	logged_state = va_arg(args, const char *);
	logged_error = va_arg(args, int);
	va_end(args);
	logs++;
}

/* DRIVER FUNCTIONS */

int main(void)
{
	unsigned int cases = 0;

	for (int profile = 0; profile < 2; profile++) {
		for (int started = 0; started < 2; started++) {
			for (int error = 0; error < 2; error++) {
				struct mhi_pci_device data = {
					.info = profile ? &mhi_embedded_sdx55_info : &other_info,
					.status = started ? 1UL : 0,
				};
				struct pci_dev device = {
					.current_state = PCI_D0,
					.data = &data,
				};
				unsigned int expected = 0;

				count = 0;
				quiesced = false;
				logs = 0;
				power_error = error ? -5 : 0;
				mhi_pci_remove(&device);
				if (started) {
					assert(operations[expected++] == DOWN);
					assert(operations[expected++] == UNPREPARE);
				}
				assert(operations[expected++] == UNREGISTER);
				if (profile) {
					assert(operations[expected++] == D3HOT);
					assert(logs == 1 && logged_error == power_error);
					assert(!strcmp(logged_state, error ? "D0" : "D3hot"));
				} else {
					assert(!logs && device.current_state == PCI_D0);
				}
				assert(count == expected && !data.status);
				cases++;
			}
		}
	}
	printf("PASS: %u actual removal cases\n", cases);
	return 0;
}

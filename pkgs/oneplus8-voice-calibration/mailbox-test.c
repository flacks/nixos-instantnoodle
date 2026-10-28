/* SPDX-License-Identifier: GPL-2.0-only */
/* Synthetic peers only: the complete production driver is inserted below. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef uint8_t u8;
typedef uint32_t u32, __le32;
typedef uint64_t __le64, dma_addr_t, phys_addr_t;
#define __packed __attribute__((packed))
#define __init
#define __exit
#define static_assert _Static_assert
#define SZ_128K (128 * 1024)
#define SZ_4M (4 * 1024 * 1024)
#define PAGE_SIZE 4096
#define GFP_KERNEL 0
#define GFP_DMA32 0
#define __GFP_ZERO 0
#define DMA_BIDIRECTIONAL 0
#define IOMMU_DOMAIN_DMA 3
#define BIT_ULL(n) (1ULL << (n))
#define IS_ALIGNED(v, a) ((v) % (a) == 0)
#define PCI_DEVFN(a, b) 0
#define cpu_to_le64(v) (v)
#define cpu_to_le32(v) (v)
#define READ_ONCE(v) (v)
#define WRITE_ONCE(v, x) ((v) = (x))
#define IS_ERR(v) ((uintptr_t)(v) >= (uintptr_t)-4095)
#define PTR_ERR(v) ((intptr_t)(v))
#define THIS_MODULE 0
#define MODULE_PARM_DESC(...)
#define MODULE_DESCRIPTION(...)
#define MODULE_LICENSE(...)
#define module_init(...)
#define module_exit(...)
#define module_param_cb(...)
#define pr_info(...) ((void)0)
#define pr_warn(...) ((void)0)
#define QCOM_SSR_BEFORE_SHUTDOWN 1
#define NOTIFY_OK 0
#define Q6VOICE_SERVICE_MVM 1
#define APR_HDR_SIZE 20
#define BUS_NOTIFY_DEL_DEVICE 2
#define BUS_NOTIFY_REMOVED_DEVICE 3

struct test_parameter { const char *name; void *address; };
static struct test_parameter parameters[20];
static int nparameters;
#define module_param(n, t, m) \
 static void __attribute__((constructor)) parameter_##n(void) \
 { parameters[nparameters++] = (struct test_parameter){#n, &n}; }
static bool set_parameter(const char *name, bool value)
{
	for (int i = 0; i < nparameters; ++i)
		if (!strcmp(parameters[i].name, name)) {
			*(bool *)parameters[i].address = value;
			return true;
		}
	return false;
}

struct iommu_domain { int type; };
struct device { void *driver; struct iommu_domain *domain; bool registered; };
struct platform_device { struct device dev; };
struct pci_dev { struct device dev; unsigned int vendor, device; };
struct mhi_controller { struct device *cntrl_dev; };
struct mhi_device { struct mhi_controller *mhi_cntrl; };
struct mhi_device_id { const char *chan; };
struct mhi_driver {
	const struct mhi_device_id *id_table;
	int (*probe)(struct mhi_device *, const struct mhi_device_id *);
	void (*remove)(struct mhi_device *);
	struct { const char *name; bool suppress_bind_attrs; } driver;
};
struct notifier_block { int (*notifier_call)(struct notifier_block *, unsigned long, void *); };
struct device_node { int unused; };
struct of_phandle_args { struct device_node *np; int args_count, args[2]; };
struct page { phys_addr_t physical; };
struct apr_hdr { uint16_t pkt_size; u8 unused[14]; u32 opcode; } __packed;
struct kernel_param { int unused; };
struct kernel_param_ops { int (*set)(const char *, const struct kernel_param *); };
struct mutex { bool locked; };
#define DEFINE_MUTEX(n) struct mutex n
static void mutex_lock(struct mutex *m) { assert(!m->locked); m->locked = true; }
static void mutex_unlock(struct mutex *m) { assert(m->locked); m->locked = false; }
typedef struct { bool locked; } spinlock_t;
#define DEFINE_SPINLOCK(n) spinlock_t n
#define spin_lock_irqsave(n, flags) do { (flags) = 0; assert(!(n)->locked); (n)->locked = true; } while (0)
#define spin_unlock_irqrestore(n, flags) do { (void)(flags); assert((n)->locked); (n)->locked = false; } while (0)
struct work_struct { int unused; };
struct delayed_work { void (*function)(struct work_struct *); bool pending; };
#define DECLARE_DELAYED_WORK(n, fn) struct delayed_work n = {.function = fn}
static void *system_wq;
static unsigned long jiffies;
#define HZ 100
#define time_before(a, b) ((long)((a) - (b)) < 0)
static void mod_delayed_work(void *wq, struct delayed_work *w, unsigned long delay) { w->pending = true; }
static void schedule_delayed_work(struct delayed_work *w, unsigned long delay) { w->pending = true; }
static void cancel_delayed_work_sync(struct delayed_work *w) { w->pending = false; }

static struct iommu_domain audio_domain_fixture = {.type = IOMMU_DOMAIN_DMA};
static struct iommu_domain modem_domain_fixture = {.type = IOMMU_DOMAIN_DMA};
static struct platform_device audio_fixture = {.dev = {.driver = (void *)1, .domain = &audio_domain_fixture, .registered = true}};
static struct pci_dev modem_fixture = {.dev = {.driver = (void *)1, .domain = &modem_domain_fixture, .registered = true}, .vendor = 0x17cb, .device = 0x0306};
static struct mhi_controller controller_fixture = {.cntrl_dev = &modem_fixture.dev};
static struct mhi_device voices[5];
static struct device_node node_fixture;
static struct page *allocated_page;
static struct notifier_block *audio_listener, *pci_listener;
static int pci_bus_type;
static int allocations, frees, maps, unmaps, pins, commands, votes;
static int audio_references, modem_references, audio_device_locks;
static int fail_command, audio_reset_command, pci_remove_command, fail_vote;
static int fail_bus_register, fail_driver_register;
static bool driver_registered;
static struct iommu_domain *bad_translation;
static u8 first_command[40];

static bool device_is_registered(struct device *dev) { return dev->registered; }
static int of_machine_is_compatible(const char *name) { return 1; }
static struct device_node *of_find_compatible_node(void *a, void *b, const char *name) { return &node_fixture; }
static int of_parse_phandle_with_args(struct device_node *n, const char *p, const char *c, int i, struct of_phandle_args *out)
{ *out = (struct of_phandle_args){.np = &node_fixture, .args_count = 2, .args = {0x1801, 0}}; return 0; }
static void of_node_put(void *n) {}
static struct platform_device *of_find_device_by_node(void *n) { ++audio_references; return &audio_fixture; }
static void put_device(struct device *d) { assert(d == &audio_fixture.dev); assert(--audio_references == 0); }
static struct pci_dev *pci_get_domain_bus_and_slot(int a, int b, int c) { ++modem_references; return &modem_fixture; }
static void pci_dev_put(struct pci_dev *d) { assert(d == &modem_fixture); assert(--modem_references == 0); }
static void device_lock(struct device *d) { assert(d == &audio_fixture.dev && ++audio_device_locks == 1); }
static void device_unlock(struct device *d) { assert(d == &audio_fixture.dev && --audio_device_locks == 0); }
static struct iommu_domain *iommu_get_domain_for_dev(struct device *d) { return d->domain; }
static unsigned int get_order(size_t n) { assert(n == SZ_4M); return 10; }
static struct page *alloc_pages(int flags, unsigned int order)
{ assert(order == 10 && !allocated_page); ++allocations; allocated_page = calloc(1, sizeof(*allocated_page)); assert(allocated_page); allocated_page->physical = SZ_4M; return allocated_page; }
static phys_addr_t page_to_phys(struct page *p) { return p->physical; }
static void __free_pages(struct page *p, unsigned int order) { ++frees; free(p); allocated_page = NULL; }
static dma_addr_t dma_map_page(struct device *d, struct page *p, int offset, size_t size, int direction)
{ assert(size == SZ_128K && p == allocated_page && !offset); ++maps; return d == &audio_fixture.dev ? 0x10000000 : 0x20000000; }
static bool dma_mapping_error(struct device *d, dma_addr_t iova) { return !iova; }
static void dma_unmap_page(struct device *d, dma_addr_t iova, size_t size, int direction) { ++unmaps; }
static phys_addr_t iommu_iova_to_phys(struct iommu_domain *d, dma_addr_t iova)
{ if (d == bad_translation) return 0; dma_addr_t base = d == &audio_domain_fixture ? 0x10000000 : 0x20000000; return iova >= base && iova < base + SZ_128K ? allocated_page->physical + iova - base : 0; }
static void *__qcom_register_ssr_notifier(const char *n, struct notifier_block *nb) { audio_listener = nb; return nb; }
#define qcom_register_ssr_notifier __qcom_register_ssr_notifier
static void qcom_unregister_ssr_notifier(void *cookie, void *nb) { audio_listener = NULL; }
static int bus_register_notifier(void *bus, struct notifier_block *nb) { if (fail_bus_register) return -ENOMEM; pci_listener = nb; return 0; }
static int bus_unregister_notifier(void *bus, struct notifier_block *nb) { pci_listener = NULL; return 0; }
static int mhi_device_get_sync(struct mhi_device *v) { if (fail_vote) return -EIO; ++votes; return 0; }
static void mhi_device_put(struct mhi_device *v) { assert(votes-- == 1); }
static void __module_get(int module) { ++pins; }
static int mhi_driver_register(struct mhi_driver *driver) { if (fail_driver_register) return -EIO; driver_registered = true; return 0; }
static void mhi_driver_unregister(struct mhi_driver *driver) { assert(driver_registered); driver_registered = false; }
static int kstrtouint(const char *text, int base, unsigned int *out) { *out = strtoul(text, NULL, base); return 0; }
static int q6voice_service_command(int service, struct apr_hdr *header)
{
	assert(service == Q6VOICE_SERVICE_MVM && header->opcode == 0x1333b && header->pkt_size == 40);
	assert(pins == 1 && allocations == 1 && maps == 2 && !frees && !unmaps);
	if (!commands) memcpy(first_command, header, sizeof(first_command));
	else assert(!memcmp(first_command, header, sizeof(first_command)));
	++commands;
	if (commands == audio_reset_command) audio_listener->notifier_call(audio_listener, QCOM_SSR_BEFORE_SHUTDOWN, NULL);
	if (commands == pci_remove_command && pci_listener) pci_listener->notifier_call(pci_listener, BUS_NOTIFY_DEL_DEVICE, &modem_fixture.dev);
	return commands == fail_command ? -ETIMEDOUT : 0;
}

/* MAILBOX SOURCE */

static int probe_voice(int n) { return mailbox_probe(&voices[n], &mailbox_ids[0]); }
static void fixture_start(bool recovery)
{
	assert(set_parameter("arm", true));
	if (recovery) set_parameter("recover", true);
	for (int i = 0; i < 5; ++i) voices[i].mhi_cntrl = &controller_fixture;
	assert(mailbox_init() == 0);
	assert(probe_voice(0) == 0);
	assert(commands == 1 && submitted && !result && !invalidated && votes == 1);
}

int main(int argc, char **argv)
{
	assert(argc == 2);
	const char *name = argv[1];
	if (!strcmp(name, "initial")) {
		fixture_start(false);
	} else if (!strcmp(name, "default-off")) {
		fixture_start(false); mailbox_remove(&voices[0]);
		assert(probe_voice(1) == -ESHUTDOWN && commands == 1 && !votes);
	} else if (!strcmp(name, "reconnect")) {
		fixture_start(true); mailbox_remove(&voices[0]);
		int ret = probe_voice(1);
		if (ret) fprintf(stderr, "retained mailbox reconnect expected 0, got %d\n", ret);
		assert(ret == 0);
		assert(commands == 2 && !result && !invalidated && votes == 1);
	} else if (!strcmp(name, "replacement-pci") || !strcmp(name, "unregistered-pci") || !strcmp(name, "audio-domain") || !strcmp(name, "modem-domain") || !strcmp(name, "audio-translation") || !strcmp(name, "modem-translation")) {
		fixture_start(true); mailbox_remove(&voices[0]);
		struct pci_dev replacement = modem_fixture;
		struct mhi_controller other_controller = {.cntrl_dev = &replacement.dev};
		struct iommu_domain other_domain = {.type = IOMMU_DOMAIN_DMA};
		if (!strcmp(name, "replacement-pci")) voices[1].mhi_cntrl = &other_controller;
		if (!strcmp(name, "unregistered-pci")) modem_fixture.dev.registered = false;
		if (!strcmp(name, "audio-domain")) audio_fixture.dev.domain = &other_domain;
		if (!strcmp(name, "modem-domain")) modem_fixture.dev.domain = &other_domain;
		if (!strcmp(name, "audio-translation")) bad_translation = &audio_domain_fixture;
		if (!strcmp(name, "modem-translation")) bad_translation = &modem_domain_fixture;
		int ret = probe_voice(1);
		if (ret != -ESHUTDOWN) fprintf(stderr, "%s must refuse changed mapping before command, got %d\n", name, ret);
		assert(ret == -ESHUTDOWN && commands == 1 && !votes && invalidated);
	} else if (!strcmp(name, "adsp-reset-before") || !strcmp(name, "pci-remove-before")) {
		fixture_start(true); mailbox_remove(&voices[0]);
		if (!strcmp(name, "adsp-reset-before")) audio_listener->notifier_call(audio_listener, QCOM_SSR_BEFORE_SHUTDOWN, NULL);
		if (!strcmp(name, "pci-remove-before") && pci_listener) pci_listener->notifier_call(pci_listener, BUS_NOTIFY_DEL_DEVICE, &modem_fixture.dev);
		assert(probe_voice(1) == -ESHUTDOWN && commands == 1 && invalidated && !votes);
	} else if (!strcmp(name, "adsp-reset-during-ack") || !strcmp(name, "pci-remove-during-ack")) {
		fixture_start(true); mailbox_remove(&voices[0]);
		if (!strcmp(name, "adsp-reset-during-ack")) audio_reset_command = 2;
		else pci_remove_command = 2;
		assert(probe_voice(1) == 0);
		assert(commands == 2 && invalidated && result == -ESHUTDOWN);
		jiffies = vote_deadline; release_vote(NULL); assert(!votes);
		mailbox_remove(&voices[1]);
		assert(probe_voice(2) == -ESHUTDOWN && commands == 2);
	} else if (!strcmp(name, "repeated") || !strcmp(name, "duplicate")) {
		fixture_start(true);
		assert(probe_voice(0) == -ESHUTDOWN && commands == 1);
		for (int i = 1; i < 5; ++i) {
			mailbox_remove(&voices[i-1]);
			assert(probe_voice(i) == 0 && !invalidated && !result && votes == 1);
			assert(probe_voice(i) == -ESHUTDOWN && commands == i + 1);
		}
	} else if (!strcmp(name, "recovery-timeout")) {
		fixture_start(true); mailbox_remove(&voices[0]); fail_command = 2;
		assert(probe_voice(1) == 0 && commands == 2 && result == -ETIMEDOUT && invalidated);
		jiffies = vote_deadline; release_vote(NULL); assert(!votes);
		mailbox_remove(&voices[1]);
		assert(probe_voice(2) == -ESHUTDOWN && commands == 2);
	} else if (!strcmp(name, "vote-failure")) {
		fixture_start(true); mailbox_remove(&voices[0]); fail_vote = 1;
		assert(probe_voice(1) == -EIO && invalidated && !votes && commands == 1);
		fail_vote = 0;
		assert(probe_voice(1) == 0 && !invalidated && !result && votes == 1 && commands == 2);
	} else if (!strcmp(name, "initial-timeout") || !strcmp(name, "initial-adsp-reset")) {
		assert(set_parameter("arm", true)); set_parameter("recover", true);
		for (int i = 0; i < 5; ++i) voices[i].mhi_cntrl = &controller_fixture;
		assert(mailbox_init() == 0);
		if (!strcmp(name, "initial-timeout")) fail_command = 1;
		else audio_reset_command = 1;
		assert(probe_voice(0) == 0 && commands == 1 && invalidated && result < 0);
		jiffies = vote_deadline; release_vote(NULL); assert(!votes);
		mailbox_remove(&voices[0]);
		assert(probe_voice(1) == -ESHUTDOWN && commands == 1);
	} else if (!strcmp(name, "unrelated-pci-event")) {
		fixture_start(true); mailbox_remove(&voices[0]);
		assert(pci_listener);
		pci_listener->notifier_call(pci_listener, BUS_NOTIFY_DEL_DEVICE, &audio_fixture.dev);
		assert(probe_voice(1) == 0 && !invalidated && !result && commands == 2);
	} else if (!strcmp(name, "init-bus-failure") || !strcmp(name, "init-driver-failure") || !strcmp(name, "initial-vote-failure")) {
		assert(set_parameter("arm", true));
		if (!strcmp(name, "init-bus-failure")) fail_bus_register = 1;
		if (!strcmp(name, "init-driver-failure")) fail_driver_register = 1;
		if (strcmp(name, "initial-vote-failure")) {
			assert(mailbox_init() < 0 && !pci_listener && !driver_registered);
			assert(!allocations && !maps && !pins && !commands);
		} else {
			voices[0].mhi_cntrl = &controller_fixture; fail_vote = 1;
			assert(mailbox_init() == 0 && probe_voice(0) == -EIO);
			assert(!submitted && !pins && !commands && !votes);
			assert(allocations == 1 && frees == 1 && maps == 2 && unmaps == 2);
			assert(!audio_listener && !audio_references && !modem_references);
			mailbox_exit(); assert(!pci_listener && !driver_registered);
		}
		printf("PASS: %s\n", name); return 0;
	} else {
		fprintf(stderr, "unknown case: %s\n", name); return 2;
	}
	assert(allocations == 1 && maps == 2 && pins == 1 && !frees && !unmaps);
	assert(!audio_device_locks && audio_references == 1 && modem_references == 1);
	/* Test process termination models a full reboot, not a driver unload. */
	free(allocated_page);
	printf("PASS: %s\n", name);
	return 0;
}

// SPDX-License-Identifier: GPL-2.0-only
/* SDX55 voice mailbox. Published mappings are retained until reboot. */
#include <linux/cma.h>
#include <linux/device/bus.h>
#include <linux/dma-map-ops.h>
#include <linux/dma-mapping.h>
#include <linux/highmem.h>
#include <linux/init.h>
#include <linux/iommu.h>
#include <linux/jiffies.h>
#include <linux/kref.h>
#include <linux/mhi.h>
#ifdef ONEPLUS8_OPERATIONAL_MODEM
#include <linux/mhi-recovery-client.h>
#define MAILBOX_GENERATION_BOUND true
#else
#define MAILBOX_GENERATION_BOUND false
#endif
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/pci.h>
#include <linux/platform_device.h>
#include <linux/remoteproc/qcom_rproc.h>
#include <linux/sizes.h>
#include <linux/spinlock.h>
#include <linux/workqueue.h>

#include "q6voice-common.h"

#define MAILBOX_SIZE SZ_128K
#define MAILBOX_ALIGNMENT SZ_4M
#define MAILBOX_PAGES (MAILBOX_SIZE / PAGE_SIZE)
#define SET_MAILBOX_CONFIG 0x0001333b

struct mailbox_command {
	struct apr_hdr hdr;
	__le64 audio_address;
	__le64 modem_address;
	__le32 size;
} __packed;

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Explicitly permit mailbox publication");

static bool recover;
module_param(recover, bool, 0400);
MODULE_PARM_DESC(recover, "Permit recovery using the original retained mailbox mappings");

static unsigned int hold_seconds = 1800;
module_param(hold_seconds, uint, 0400);
MODULE_PARM_DESC(hold_seconds, "Bounded MHI wake vote, from 1 to 3600 seconds");

static int result = -EINPROGRESS;
module_param(result, int, 0444);
static bool submitted;
module_param(submitted, bool, 0444);
static bool invalidated;
module_param(invalidated, bool, 0444);
static bool wake_vote;
module_param(wake_vote, bool, 0444);

/* These references and mappings survive probe removal after publication. */
static struct platform_device *audio;
static struct pci_dev *modem;
static struct page *mailbox_pages;
static dma_addr_t audio_iova, modem_iova;
static struct iommu_domain *audio_mapping_domain, *modem_mapping_domain;
static struct mhi_device *voice;
static void *ssr_cookie;
static DEFINE_MUTEX(mailbox_lock);
/* Notification callbacks cannot wait for the APR command's mutex. */
static DEFINE_SPINLOCK(mailbox_state_lock);
static bool audio_invalidated, pci_invalidated;
static unsigned long long attempted_generation, publication_generation;
static unsigned long long publication_sequence;
static unsigned long vote_deadline;
static void release_vote(struct work_struct *work);
static DECLARE_DELAYED_WORK(vote_work, release_vote);

/* Probe runs while Mission children are being created, before the final
 * transport-ready callback. Bind to the real child, not that later receipt.
 * The short lease joins reset/closure across the external APR command.
 */
static bool mailbox_generation_current(struct mhi_device *mhi_dev, u64 generation)
{
#ifdef ONEPLUS8_OPERATIONAL_MODEM
	struct mhi_controller *c = mhi_dev->mhi_cntrl;

	return generation && c->recovery && !mhi_recovery_blocked(c) &&
		!READ_ONCE(mhi_dev->recovery_retired) &&
		READ_ONCE(mhi_dev->recovery_generation) == generation &&
		mhi_recovery_context_generation(c) == generation;
#else
	return !generation;
#endif
}

static int mailbox_generation_get(struct mhi_device *mhi_dev, u64 *generation)
{
#ifdef ONEPLUS8_OPERATIONAL_MODEM
	struct mhi_controller *c = mhi_dev->mhi_cntrl;
	int token = mhi_recovery_operation_get(c);

	if (token <= 0)
		return token ? token : -EOPNOTSUPP;
	*generation = mhi_recovery_context_generation(c);
	if (!mailbox_generation_current(mhi_dev, *generation)) {
		mhi_recovery_operation_put(c, token);
		return -ESHUTDOWN;
	}
	return token;
#else
	*generation = 0;
	return 0;
#endif
}

static void mailbox_generation_put(struct mhi_device *mhi_dev, int token)
{
#ifdef ONEPLUS8_OPERATIONAL_MODEM
	mhi_recovery_operation_put(mhi_dev->mhi_cntrl, token);
#endif
}

/* One atomic, metadata-only observation; no caller can label a publication. */
static int publication_get(char *buf, const struct kernel_param *kp)
{
	unsigned long flags;
	int length;

	spin_lock_irqsave(&mailbox_state_lock, flags);
	length = scnprintf(buf, PAGE_SIZE,
		"{\"version\":1,\"generation_bound\":%s,\"attempt_generation\":%llu,"
		"\"generation\":%llu,\"sequence\":%llu,\"result\":%d,"
		"\"submitted\":%s,\"invalidated\":%s,\"permanent_fault\":%s}\n",
		MAILBOX_GENERATION_BOUND ? "true" : "false", attempted_generation,
		publication_generation, publication_sequence, result,
		submitted ? "true" : "false", invalidated ? "true" : "false",
		(audio_invalidated || pci_invalidated) ? "true" : "false");
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	return length;
}

static const struct kernel_param_ops publication_ops = {
	.get = publication_get,
};
module_param_cb(publication, &publication_ops, NULL, 0400);
MODULE_PARM_DESC(publication, "Versioned acknowledged mailbox publication identity");

static void release_vote(struct work_struct *work)
{
	unsigned long now;

	mutex_lock(&mailbox_lock);
	now = jiffies;
	if (wake_vote && time_before(now, vote_deadline)) {
		/* A renewal may have overtaken a callback waiting for this lock. */
		mod_delayed_work(system_wq, &vote_work, vote_deadline - now);
	} else if (wake_vote) {
		mhi_device_put(voice);
		wake_vote = false;
		pr_info("oneplus8-voice-mailbox: wake vote released; mappings retained until reboot\n");
	}
	mutex_unlock(&mailbox_lock);
}

/* Renew the wake vote only; never republish or recycle firmware memory. */
static int renew_vote(const char *value, const struct kernel_param *kp)
{
	unsigned int seconds;
	int ret;

	ret = kstrtouint(value, 0, &seconds);
	if (ret)
		return ret;
	if (!seconds || seconds > 3600)
		return -EINVAL;

	mutex_lock(&mailbox_lock);
	if (!voice || !submitted || READ_ONCE(result) || READ_ONCE(invalidated)) {
		ret = -ESHUTDOWN;
		goto unlock;
	}
	if (!mailbox_generation_current(voice, publication_generation)) {
		ret = -ESHUTDOWN;
		goto unlock;
	}
	if (!wake_vote) {
		ret = mhi_device_get_sync(voice);
		if (ret)
			goto unlock;
		if (READ_ONCE(invalidated)) {
			mhi_device_put(voice);
			ret = -ESHUTDOWN;
			goto unlock;
		}
		wake_vote = true;
	}
	vote_deadline = jiffies + seconds * HZ;
	mod_delayed_work(system_wq, &vote_work, seconds * HZ);
	ret = 0;
unlock:
	mutex_unlock(&mailbox_lock);
	return ret;
}

static const struct kernel_param_ops renew_vote_ops = {
	.set = renew_vote,
};
module_param_cb(renew_seconds, &renew_vote_ops, NULL, 0200);
MODULE_PARM_DESC(renew_seconds, "Renew an acknowledged mailbox wake vote for 1 to 3600 seconds");

static int audio_reset(struct notifier_block *nb, unsigned long event, void *data)
{
	unsigned long flags;

	if (event == QCOM_SSR_BEFORE_SHUTDOWN) {
		spin_lock_irqsave(&mailbox_state_lock, flags);
		audio_invalidated = true;
		WRITE_ONCE(invalidated, true);
		spin_unlock_irqrestore(&mailbox_state_lock, flags);
		pr_warn("oneplus8-voice-mailbox: audio reset; retain mappings until reboot\n");
	}
	return NOTIFY_OK;
}

static int pci_removed(struct notifier_block *nb, unsigned long event, void *data)
{
	unsigned long flags;

	if (event != BUS_NOTIFY_DEL_DEVICE)
		return NOTIFY_OK;
	spin_lock_irqsave(&mailbox_state_lock, flags);
	if (submitted && data == &modem->dev) {
		pci_invalidated = true;
		WRITE_ONCE(invalidated, true);
	}
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	return NOTIFY_OK;
}

static struct notifier_block pci_notifier = {
	.notifier_call = pci_removed,
};

static bool mailbox_faulted(void)
{
	return READ_ONCE(audio_invalidated) || READ_ONCE(pci_invalidated);
}

static struct notifier_block audio_notifier = {
	.notifier_call = audio_reset,
};

static bool mailbox_physical_valid(phys_addr_t physical)
{
	return IS_ALIGNED(physical, MAILBOX_ALIGNMENT) &&
		physical <= BIT_ULL(32) - MAILBOX_SIZE;
}

static struct page *mailbox_alloc(struct device *dev, struct cma **pool)
{
	struct page *pages;
	unsigned long pfn;
	unsigned int i;

	/* Keep the stock alignment even though the mailbox is only 128 KiB. */
	*pool = dev_get_cma_area(dev);
	if (IS_ENABLED(CONFIG_DMA_CMA) && *pool) {
		pages = cma_alloc(*pool, MAILBOX_PAGES,
				  get_order(MAILBOX_ALIGNMENT), true);
		if (pages && mailbox_physical_valid(page_to_phys(pages))) {
			pfn = page_to_pfn(pages);
			for (i = 0; i < MAILBOX_PAGES; i++)
				clear_highpage(pfn_to_page(pfn + i));
			pr_info("oneplus8-voice-mailbox: allocated aligned 128 KiB from CMA\n");
			return pages;
		}
		if (pages)
			cma_release(*pool, pages, MAILBOX_PAGES);
	}
	*pool = NULL;
	return alloc_pages(GFP_KERNEL | GFP_DMA32 | __GFP_ZERO,
			   get_order(MAILBOX_ALIGNMENT));
}

static bool mapping_matches(struct iommu_domain *domain, dma_addr_t iova,
			    phys_addr_t physical)
{
	size_t offset;

	for (offset = 0; offset < MAILBOX_SIZE; offset += PAGE_SIZE)
		if (iommu_iova_to_phys(domain, iova + offset) != physical + offset)
			return false;
	return iommu_iova_to_phys(domain, iova + MAILBOX_SIZE - 1) ==
		physical + MAILBOX_SIZE - 1;
}

/* The MHI child's device lock keeps parent removal behind this probe. */
static bool mailbox_mapping_intact(struct mhi_device *mhi_dev)
{
	struct iommu_domain *adsp_domain, *pci_domain;
	phys_addr_t physical;

	if (&modem->dev != mhi_dev->mhi_cntrl->cntrl_dev ||
	    !device_is_registered(&modem->dev) || !audio->dev.driver)
		return false;
	adsp_domain = iommu_get_domain_for_dev(&audio->dev);
	pci_domain = iommu_get_domain_for_dev(&modem->dev);
	if (adsp_domain != audio_mapping_domain ||
	    pci_domain != modem_mapping_domain ||
	    adsp_domain->type != IOMMU_DOMAIN_DMA ||
	    pci_domain->type != IOMMU_DOMAIN_DMA)
		return false;
	physical = page_to_phys(mailbox_pages);
	return mapping_matches(adsp_domain, audio_iova, physical) &&
		mapping_matches(pci_domain, modem_iova, physical);
}

static int mailbox_publish(struct mhi_device *mhi_dev)
{
	struct mailbox_command command = {};
	unsigned long flags;
	u64 generation;
	bool generation_current;
	int token, ret;

	if (mailbox_faulted())
		return -ESHUTDOWN;
	token = mailbox_generation_get(mhi_dev, &generation);
	if (token < 0)
		return token;
	if (publication_sequence == ~0ULL ||
	    (MAILBOX_GENERATION_BOUND && generation <= attempted_generation)) {
		ret = -ESTALE;
		goto put_generation;
	}
	ret = mhi_device_get_sync(mhi_dev);
	if (ret)
		goto put_generation;
	if (mailbox_faulted() || (READ_ONCE(invalidated) && !submitted) ||
	    !mailbox_generation_current(mhi_dev, generation)) {
		mhi_device_put(mhi_dev);
		ret = -ESHUTDOWN;
		goto put_generation;
	}
	voice = mhi_dev;
	wake_vote = true;
	command.hdr.pkt_size = sizeof(command);
	command.hdr.opcode = SET_MAILBOX_CONFIG;
	command.audio_address = cpu_to_le64(audio_iova | BIT_ULL(32));
	command.modem_address = cpu_to_le64(modem_iova);
	command.size = cpu_to_le32(MAILBOX_SIZE);

	/* All publications retain the original pages and one module reference. */
	if (!submitted)
		__module_get(THIS_MODULE);
	spin_lock_irqsave(&mailbox_state_lock, flags);
	submitted = true;
	attempted_generation = generation;
	publication_sequence++;
	publication_generation = 0;
	WRITE_ONCE(result, -EINPROGRESS);
	WRITE_ONCE(invalidated, true);
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	ret = q6voice_service_command(Q6VOICE_SERVICE_MVM, &command.hdr);
	generation_current = mailbox_generation_current(mhi_dev, generation);
	spin_lock_irqsave(&mailbox_state_lock, flags);
	if (!ret && (audio_invalidated || pci_invalidated))
		ret = -ESHUTDOWN;
	WRITE_ONCE(result, ret);
	WRITE_ONCE(invalidated, !!ret || !generation_current);
	if (!ret && generation_current)
		publication_generation = generation;
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	pr_info("oneplus8-voice-mailbox: configuration result %d; 128 KiB retained until reboot\n",
		ret);
	vote_deadline = jiffies + ((ret || !generation_current) ? 0 : hold_seconds * HZ);
	schedule_delayed_work(&vote_work, (ret || !generation_current) ? 0 : hold_seconds * HZ);
	ret = 0; /* Submitted memory is retained even after an uncertain reply. */
put_generation:
	mailbox_generation_put(mhi_dev, token);
	return ret;
}

static int mailbox_probe(struct mhi_device *mhi_dev,
			 const struct mhi_device_id *id)
{
	struct iommu_domain *audio_domain, *modem_domain;
	struct cma *pool;
	struct of_phandle_args args;
	struct device_node *node;
	phys_addr_t physical;
	unsigned long flags;
	int ret;

	static_assert(sizeof(struct mailbox_command) == APR_HDR_SIZE + 20);
	mutex_lock(&mailbox_lock);
	if (submitted || invalidated) {
		ret = -ESHUTDOWN;
		if (recover && submitted && invalidated && !result && !voice &&
		    !mailbox_faulted()) {
			device_lock(&audio->dev);
			if (mailbox_mapping_intact(mhi_dev))
				ret = mailbox_publish(mhi_dev);
			device_unlock(&audio->dev);
		}
		mutex_unlock(&mailbox_lock);
		return ret;
	}
	modem = pci_get_domain_bus_and_slot(2, 1, PCI_DEVFN(0, 0));
	if (!modem || modem->vendor != 0x17cb || modem->device != 0x0306 ||
	    &modem->dev != mhi_dev->mhi_cntrl->cntrl_dev) {
		ret = -ENODEV;
		goto put_modem;
	}
	node = of_find_compatible_node(NULL, NULL, "qcom,q6asm-dais");
	if (!node) {
		ret = -ENODEV;
		goto put_modem;
	}
	ret = of_parse_phandle_with_args(node, "iommus", "#iommu-cells", 0, &args);
	if (ret) {
		of_node_put(node);
		goto put_modem;
	}
	of_node_put(args.np);
	if (args.args_count != 2 || args.args[0] != 0x1801 || args.args[1]) {
		of_node_put(node);
		ret = -EINVAL;
		goto put_modem;
	}
	audio = of_find_device_by_node(node);
	of_node_put(node);
	if (!audio) {
		ret = -ENODEV;
		goto put_modem;
	}
	device_lock(&audio->dev);
	if (!audio->dev.driver) {
		ret = -ENODEV;
		goto put_audio;
	}
	audio_domain = iommu_get_domain_for_dev(&audio->dev);
	modem_domain = iommu_get_domain_for_dev(&modem->dev);
	if (!audio_domain || !modem_domain || audio_domain == modem_domain ||
	    audio_domain->type != IOMMU_DOMAIN_DMA ||
	    modem_domain->type != IOMMU_DOMAIN_DMA) {
		ret = -EINVAL;
		goto put_audio;
	}
	mailbox_pages = mailbox_alloc(&modem->dev, &pool);
	if (!mailbox_pages) {
		ret = -ENOMEM;
		goto put_audio;
	}
	physical = page_to_phys(mailbox_pages);
	if (!mailbox_physical_valid(physical)) {
		ret = -ERANGE;
		goto free_pages;
	}
	audio_iova = dma_map_page(&audio->dev, mailbox_pages, 0, MAILBOX_SIZE,
				  DMA_BIDIRECTIONAL);
	if (dma_mapping_error(&audio->dev, audio_iova)) {
		ret = -EIO;
		goto free_pages;
	}
	modem_iova = dma_map_page(&modem->dev, mailbox_pages, 0, MAILBOX_SIZE,
				  DMA_BIDIRECTIONAL);
	if (dma_mapping_error(&modem->dev, modem_iova)) {
		ret = -EIO;
		goto unmap_audio;
	}
	if (audio_iova + MAILBOX_SIZE > BIT_ULL(32) ||
	    !mapping_matches(audio_domain, audio_iova, physical) ||
	    !mapping_matches(modem_domain, modem_iova, physical)) {
		ret = -ERANGE;
		goto unmap_modem;
	}
	audio_mapping_domain = audio_domain;
	modem_mapping_domain = modem_domain;
	ssr_cookie = qcom_register_ssr_notifier("adsp", &audio_notifier);
	if (IS_ERR(ssr_cookie)) {
		ret = PTR_ERR(ssr_cookie);
		goto unmap_modem;
	}
	ret = mailbox_publish(mhi_dev);
	if (ret)
		goto unregister_notifier;
	device_unlock(&audio->dev);
	mutex_unlock(&mailbox_lock);
	return 0;

unregister_notifier:
	qcom_unregister_ssr_notifier(ssr_cookie, &audio_notifier);
unmap_modem:
	dma_unmap_page(&modem->dev, modem_iova, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
unmap_audio:
	dma_unmap_page(&audio->dev, audio_iova, MAILBOX_SIZE, DMA_BIDIRECTIONAL);
free_pages:
	if (IS_ENABLED(CONFIG_DMA_CMA) && pool)
		cma_release(pool, mailbox_pages, MAILBOX_PAGES);
	else
		__free_pages(mailbox_pages, get_order(MAILBOX_ALIGNMENT));
put_audio:
	device_unlock(&audio->dev);
	put_device(&audio->dev);
put_modem:
	pci_dev_put(modem);
	spin_lock_irqsave(&mailbox_state_lock, flags);
	WRITE_ONCE(result, ret);
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	mutex_unlock(&mailbox_lock);
	return ret;
}

static void mailbox_remove(struct mhi_device *mhi_dev)
{
	unsigned long flags;

	cancel_delayed_work_sync(&vote_work);
	mutex_lock(&mailbox_lock);
	spin_lock_irqsave(&mailbox_state_lock, flags);
	WRITE_ONCE(invalidated, true);
	spin_unlock_irqrestore(&mailbox_state_lock, flags);
	if (wake_vote) {
		mhi_device_put(mhi_dev);
		wake_vote = false;
	}
	voice = NULL;
	pr_warn("oneplus8-voice-mailbox: modem removed; mappings retained until reboot\n");
	mutex_unlock(&mailbox_lock);
}

static const struct mhi_device_id mailbox_ids[] = {
	{ .chan = "AUDIO_VOICE_0" },
	{},
};

/* Intentionally no MODULE_DEVICE_TABLE: this diagnostic must not autoload. */
static struct mhi_driver mailbox_driver = {
	.id_table = mailbox_ids,
	.probe = mailbox_probe,
	.remove = mailbox_remove,
	.driver = {
		.name = "oneplus8-voice-mailbox-probe",
		.suppress_bind_attrs = true,
	},
};

static int __init mailbox_init(void)
{
	int ret;

	if (!arm || !hold_seconds || hold_seconds > 3600)
		return -EINVAL;
	if (!of_machine_is_compatible("oneplus,instantnoodle"))
		return -ENODEV;
	ret = bus_register_notifier(&pci_bus_type, &pci_notifier);
	if (ret)
		return ret;
	ret = mhi_driver_register(&mailbox_driver);
	if (ret)
		bus_unregister_notifier(&pci_bus_type, &pci_notifier);
	return ret;
}

static void __exit mailbox_exit(void)
{
	/* A submitted command pins this module, so only unsubmitted probes exit. */
	mhi_driver_unregister(&mailbox_driver);
	bus_unregister_notifier(&pci_bus_type, &pci_notifier);
}

module_init(mailbox_init);
module_exit(mailbox_exit);
MODULE_DESCRIPTION("OnePlus 8 retained voice mailbox");
MODULE_LICENSE("GPL");

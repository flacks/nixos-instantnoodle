// SPDX-License-Identifier: GPL-2.0-only
/* Bounded calibration provider for owner-operated VoiceMMode1 diagnostics. */
#include <linux/dma-mapping.h>
#include <linux/init.h>
#include <linux/iommu.h>
#include <linux/mm.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_platform.h>
#include <linux/platform_device.h>
#include <linux/remoteproc/qcom_rproc.h>

#include "q6cvs.h"
#include "q6mvm.h"
#include "q6voice-common.h"
#include "mfc.h"
#include "volume.h"
#include "stream-data.h"
#include "device-data.h"
#include "processor-data.h"

#define CVD_MAP_PHYSICAL	0x00011334
#define CVD_MAP_RESPONSE	0x00011336
#define CVD_UNMAP	0x00011337
#define CVS_REGISTER	0x0001307d
#define CVS_DEREGISTER	0x0001307e
#define CVP_REGISTER_DEVICE	0x00011371
#define CVP_DEREGISTER_DEVICE	0x00011372
#define CVP_REGISTER_STATIC	0x00013079
#define CVP_DEREGISTER_STATIC	0x0001307a
#define CVP_REGISTER_DYNAMIC	0x0001307b
#define CVP_DEREGISTER_DYNAMIC	0x0001307c
#define DEVICE_OFFSET	ALIGN(sizeof(stream_data), 128)
#define STATIC_OFFSET	ALIGN(DEVICE_OFFSET + sizeof(device_data), 128)
#define DYNAMIC_OFFSET	ALIGN(STATIC_OFFSET + sizeof(processor_static_data), 128)
#define DATA_ORDER	4
#define DATA_SIZE	(PAGE_SIZE << DATA_ORDER)

struct memory_table {
	__le64 next_address;
	__le32 next_size;
	__le64 address;
	__le32 size;
} __packed;

struct map_command {
	struct apr_hdr hdr;
	__le64 address;
	__le32 table_size;
	u8 cached;
	__le16 cache_line_size;
	__le32 access;
	__le32 page_size;
	u8 min_width;
	u8 max_width;
} __packed;

struct register_command {
	struct apr_hdr hdr;
	__le32 handle;
	__le64 address;
	__le32 size;
	u8 columns[sizeof(stream_columns)];
} __packed;

struct dynamic_command {
	struct apr_hdr hdr;
	__le32 handle;
	__le64 address;
	__le32 size;
	u8 columns[sizeof(processor_dynamic_columns)];
} __packed;

struct unmap_command {
	struct apr_hdr hdr;
	__le32 handle;
} __packed;

struct device_command {
	struct apr_hdr hdr;
	__le32 handle;
	__le64 address;
	__le32 size;
} __packed;

static bool rx_mfc;
module_param(rx_mfc, bool, 0400);
MODULE_PARM_DESC(rx_mfc, "Configure stock stereo receive mixing before calibration");
static int mixer_result = -EINPROGRESS;
static int format_result = -EINPROGRESS;
module_param(mixer_result, int, 0444);
module_param(format_result, int, 0444);

static bool arm;
module_param(arm, bool, 0400);
MODULE_PARM_DESC(arm, "Permit calibration on VoiceMMode1 sessions");
static bool device_config;
module_param(device_config, bool, 0400);
MODULE_PARM_DESC(device_config, "Add factory TX 11 / RX 15 device configuration");
static unsigned int processor_calibration;
module_param(processor_calibration, uint, 0400);
MODULE_PARM_DESC(processor_calibration, "0: none, 1: static, 2: static and dynamic");
static bool static_registered, static_deregistered;
static bool dynamic_registered, dynamic_deregistered;
module_param(static_registered, bool, 0444);
module_param(static_deregistered, bool, 0444);
module_param(dynamic_registered, bool, 0444);
module_param(dynamic_deregistered, bool, 0444);
static int result = -EINPROGRESS;
module_param(result, int, 0444);
static bool mapped, registered, deregistered, unmapped, retained, invalidated;
static bool device_registered, device_deregistered;
module_param(device_registered, bool, 0444);
module_param(device_deregistered, bool, 0444);
module_param(mapped, bool, 0444);
module_param(registered, bool, 0444);
module_param(deregistered, bool, 0444);
module_param(unmapped, bool, 0444);
module_param(retained, bool, 0444);
module_param(invalidated, bool, 0444);

static unsigned int prepared, released;
module_param(prepared, uint, 0444);
module_param(released, uint, 0444);
static DEFINE_MUTEX(stream_lock);
static bool active;
static u32 memory_handle;
static struct platform_device *audio;
static struct page *table_page, *data_page;
static dma_addr_t table_iova, data_iova;
static struct q6voice_session *mvm, *cvs, *cvp;
static void *ssr_cookie;

/* -1 means that this session has no acknowledged gain or mute command. */
static int rx_volume_step = -1;
static int rx_muted = -1;
static int rx_volume_result = -EINPROGRESS;
module_param(rx_volume_result, int, 0400);

static int stream_set_rx_volume(void *cookie, unsigned int volume)
{
	unsigned int step;
	int ret;

	if (cookie != &memory_handle || volume > 100)
		return -EINVAL;
	step = DIV_ROUND_CLOSEST((100 - volume) * VOICE_RX_VOLUME_MAX_STEP, 100);

	mutex_lock(&stream_lock);
	if (!active || !registered || !dynamic_registered || !cvp ||
	    READ_ONCE(invalidated)) {
		ret = -ESHUTDOWN;
		goto out;
	}
	/* Set gain while still muted, so resuming never exposes the old gain. */
	if (volume && rx_volume_step != step) {
		/* A lost reply can leave the command applied on the DSP. */
		rx_volume_step = -1;
		ret = voice_rx_volume_set(cvp, step, &invalidated);
		if (ret)
			goto out;
		rx_volume_step = step;
	}
	if (rx_muted != !volume) {
		rx_muted = -1;
		ret = voice_rx_mute_set(cvp, !volume, &invalidated);
		if (ret)
			goto out;
		rx_muted = !volume;
	}
	ret = READ_ONCE(invalidated) ? -ESHUTDOWN : 0;
out:
	rx_volume_result = ret;
	mutex_unlock(&stream_lock);
	return ret;
}

/* The ALSA path owns writes; these parameters only expose acknowledgments. */
module_param(rx_volume_step, int, 0400);
module_param(rx_muted, int, 0400);

static int audio_reset(struct notifier_block *nb, unsigned long event, void *data)
{
	if (event == QCOM_SSR_BEFORE_SHUTDOWN)
		WRITE_ONCE(invalidated, true);
	return NOTIFY_OK;
}

static struct notifier_block audio_notifier = {
	.notifier_call = audio_reset,
};

static bool mapping_valid(struct iommu_domain *domain, dma_addr_t iova,
			  struct page *page, size_t size)
{
	size_t offset;

	if (!IS_ALIGNED(iova, PAGE_SIZE) || iova >= BIT_ULL(32) ||
	    size > BIT_ULL(32) - iova)
		return false;
	for (offset = 0; offset < size; offset += PAGE_SIZE) {
		if (iommu_iova_to_phys(domain, iova + offset) !=
		    page_to_phys(page) + offset ||
		    iommu_iova_to_phys(domain, iova + offset + PAGE_SIZE - 1) !=
		    page_to_phys(page) + offset + PAGE_SIZE - 1)
			return false;
	}
	return true;
}

static int stream_prepare(struct q6voice_session *mvm_session,
			  struct q6voice_session *cvs_session,
			  struct q6voice_session *cvp_session, void **cookie)
{
	struct device_command devreg = {};
	struct dynamic_command dynreg = {};
	struct register_command reg = {};
	struct map_command map = {};
	struct iommu_domain *domain;
	struct memory_table *table;
	int ret;

	*cookie = NULL;
	mutex_lock(&stream_lock);
	if (active || READ_ONCE(invalidated)) {
		ret = -ESHUTDOWN;
		goto out;
	}
	device_lock(&audio->dev);
	domain = iommu_get_domain_for_dev(&audio->dev);
	if (!audio->dev.driver || !domain || domain->type != IOMMU_DOMAIN_DMA) {
		ret = -ENODEV;
		goto unlock;
	}
	mvm = mvm_session;
	cvs = cvs_session;
	cvp = cvp_session;
	mapped = false;
	registered = false;
	static_registered = false;
	static_deregistered = false;
	dynamic_registered = false;
	dynamic_deregistered = false;
	rx_volume_step = -1;
	rx_muted = -1;
	rx_volume_result = -EINPROGRESS;
	device_registered = false;
	device_deregistered = false;
	deregistered = false;
	unmapped = false;
	if (rx_mfc) {
		ret = voice_mfc_configure(cvp, &invalidated, &mixer_result,
					  &format_result);
		if (ret)
			goto unlock;
	}
	table_page = alloc_page(GFP_KERNEL | GFP_DMA32 | __GFP_ZERO);
	data_page = alloc_pages(GFP_KERNEL | GFP_DMA32 | __GFP_ZERO, DATA_ORDER);
	if (!table_page || !data_page) {
		ret = -ENOMEM;
		goto free_pages;
	}
	memcpy(page_address(data_page), stream_data, sizeof(stream_data));
	if (device_config)
		memcpy(page_address(data_page) + DEVICE_OFFSET, device_data,
		       sizeof(device_data));
	if (processor_calibration) {
		memcpy(page_address(data_page) + STATIC_OFFSET,
		       processor_static_data, sizeof(processor_static_data));
		if (processor_calibration == 2)
			memcpy(page_address(data_page) + DYNAMIC_OFFSET,
			       processor_dynamic_data, sizeof(processor_dynamic_data));
	}
	data_iova = dma_map_page(&audio->dev, data_page, 0, DATA_SIZE,
				 DMA_BIDIRECTIONAL);
	if (dma_mapping_error(&audio->dev, data_iova)) {
		ret = -EIO;
		goto free_pages;
	}
	table = page_address(table_page);
	table->address = cpu_to_le64(data_iova | BIT_ULL(32));
	table->size = cpu_to_le32(DATA_SIZE);
	table_iova = dma_map_page(&audio->dev, table_page, 0, PAGE_SIZE,
				  DMA_BIDIRECTIONAL);
	if (dma_mapping_error(&audio->dev, table_iova)) {
		ret = -EIO;
		goto unmap_data;
	}
	if (!mapping_valid(domain, data_iova, data_page, DATA_SIZE) ||
	    !mapping_valid(domain, table_iova, table_page, PAGE_SIZE)) {
		ret = -ERANGE;
		goto unmap_table;
	}
	if (READ_ONCE(invalidated)) {
		ret = -ESHUTDOWN;
		goto unmap_table;
	}
	map.hdr.pkt_size = sizeof(map);
	map.hdr.opcode = CVD_MAP_PHYSICAL;
	map.address = cpu_to_le64(table_iova | BIT_ULL(32));
	map.table_size = cpu_to_le32(sizeof(*table));
	map.cached = 1;
	map.cache_line_size = cpu_to_le16(128);
	map.access = cpu_to_le32(3);
	map.page_size = cpu_to_le32(PAGE_SIZE);
	map.min_width = 8;
	map.max_width = 64;

	/* q6voice pins this provider before the first DSP publication. */
	active = true;
	retained = true;
	*cookie = &memory_handle;
	ret = q6voice_common_send_response(mvm, &map.hdr, CVD_MAP_RESPONSE,
					   0, &memory_handle);
	if (ret || !memory_handle || READ_ONCE(invalidated)) {
		ret = ret ?: -EPROTO;
		goto unlock;
	}
	mapped = true;
	reg.hdr.pkt_size = sizeof(reg);
	reg.hdr.opcode = CVS_REGISTER;
	reg.handle = cpu_to_le32(memory_handle);
	reg.address = cpu_to_le64(data_iova | BIT_ULL(32));
	reg.size = cpu_to_le32(sizeof(stream_data));
	memcpy(reg.columns, stream_columns, sizeof(stream_columns));
	ret = q6voice_common_send(cvs, &reg.hdr);
	if (ret || READ_ONCE(invalidated)) {
		ret = ret ?: -ESHUTDOWN;
		goto unlock;
	}
	registered = true;
	if (device_config) {
		devreg.hdr.pkt_size = sizeof(devreg);
		devreg.hdr.opcode = CVP_REGISTER_DEVICE;
		devreg.handle = cpu_to_le32(memory_handle);
		devreg.address = cpu_to_le64((data_iova + DEVICE_OFFSET) | BIT_ULL(32));
		devreg.size = cpu_to_le32(sizeof(device_data));
		ret = q6voice_common_send(cvp, &devreg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		device_registered = true;
	}
	if (processor_calibration) {
		reg.hdr.opcode = CVP_REGISTER_STATIC;
		reg.address = cpu_to_le64((data_iova + STATIC_OFFSET) | BIT_ULL(32));
		reg.size = cpu_to_le32(sizeof(processor_static_data));
		memcpy(reg.columns, processor_static_columns,
		       sizeof(processor_static_columns));
		ret = q6voice_common_send(cvp, &reg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		static_registered = true;
	}
	if (processor_calibration == 2) {
		dynreg.hdr.pkt_size = sizeof(dynreg);
		dynreg.hdr.opcode = CVP_REGISTER_DYNAMIC;
		dynreg.handle = cpu_to_le32(memory_handle);
		dynreg.address = cpu_to_le64((data_iova + DYNAMIC_OFFSET) | BIT_ULL(32));
		dynreg.size = cpu_to_le32(sizeof(processor_dynamic_data));
		memcpy(dynreg.columns, processor_dynamic_columns,
		       sizeof(processor_dynamic_columns));
		ret = q6voice_common_send(cvp, &dynreg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		dynamic_registered = true;
	}
	prepared++;
	ret = 0;
	goto unlock;

unmap_table:
	dma_unmap_page(&audio->dev, table_iova, PAGE_SIZE, DMA_BIDIRECTIONAL);
unmap_data:
	dma_unmap_page(&audio->dev, data_iova, DATA_SIZE, DMA_BIDIRECTIONAL);
free_pages:
	if (data_page)
		__free_pages(data_page, DATA_ORDER);
	if (table_page)
		__free_page(table_page);
	data_page = NULL;
	table_page = NULL;
unlock:
	device_unlock(&audio->dev);
	result = ret;
	pr_info("oneplus8-voice-calibration: prepare result %d; prepared=%u retained=%u\n",
		ret, prepared, retained);
out:
	mutex_unlock(&stream_lock);
	return ret;
}

static int stream_release(void *cookie)
{
	struct unmap_command unmap = {};
	struct apr_pkt dereg = {};
	struct iommu_domain *domain;
	int ret;

	mutex_lock(&stream_lock);
	if (!active || cookie != &memory_handle || !registered ||
	    (device_config && !device_registered) ||
	    (processor_calibration && !static_registered) ||
	    (processor_calibration == 2 && !dynamic_registered) ||
	    READ_ONCE(invalidated)) {
		ret = -ESHUTDOWN;
		goto out;
	}
	device_lock(&audio->dev);
	domain = iommu_get_domain_for_dev(&audio->dev);
	if (!audio->dev.driver || !domain || domain->type != IOMMU_DOMAIN_DMA ||
	    !mapping_valid(domain, data_iova, data_page, DATA_SIZE) ||
	    !mapping_valid(domain, table_iova, table_page, PAGE_SIZE)) {
		ret = -ENODEV;
		goto unlock;
	}
	dereg.hdr.pkt_size = APR_HDR_SIZE;
	if (processor_calibration == 2) {
		dereg.hdr.opcode = CVP_DEREGISTER_DYNAMIC;
		ret = q6voice_common_send(cvp, &dereg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		dynamic_deregistered = true;
	}
	if (processor_calibration) {
		dereg.hdr.opcode = CVP_DEREGISTER_STATIC;
		ret = q6voice_common_send(cvp, &dereg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		static_deregistered = true;
	}
	if (device_config) {
		dereg.hdr.opcode = CVP_DEREGISTER_DEVICE;
		ret = q6voice_common_send(cvp, &dereg.hdr);
		if (ret || READ_ONCE(invalidated)) {
			ret = ret ?: -ESHUTDOWN;
			goto unlock;
		}
		device_deregistered = true;
	}
	dereg.hdr.opcode = CVS_DEREGISTER;
	ret = q6voice_common_send(cvs, &dereg.hdr);
	if (ret || READ_ONCE(invalidated)) {
		ret = ret ?: -ESHUTDOWN;
		goto unlock;
	}
	deregistered = true;
	unmap.hdr.pkt_size = sizeof(unmap);
	unmap.hdr.opcode = CVD_UNMAP;
	unmap.handle = cpu_to_le32(memory_handle);
	ret = q6voice_common_send(mvm, &unmap.hdr);
	if (ret || READ_ONCE(invalidated)) {
		ret = ret ?: -ESHUTDOWN;
		goto unlock;
	}
	unmapped = true;
	dma_unmap_page(&audio->dev, table_iova, PAGE_SIZE, DMA_BIDIRECTIONAL);
	dma_unmap_page(&audio->dev, data_iova, DATA_SIZE, DMA_BIDIRECTIONAL);
	__free_pages(data_page, DATA_ORDER);
	__free_page(table_page);
	data_page = NULL;
	table_page = NULL;
	mvm = NULL;
	cvs = NULL;
	cvp = NULL;
	active = false;
	retained = false;
	released++;
unlock:
	device_unlock(&audio->dev);
out:
	result = ret;
	pr_info("oneplus8-voice-calibration: release result %d; released=%u retained=%u\n",
		ret, released, retained);
	mutex_unlock(&stream_lock);
	return ret;
}

static const struct q6voice_calibration_ops stream_ops = {
	.owner = THIS_MODULE,
	.prepare = stream_prepare,
	.release = stream_release,
	.set_rx_volume = stream_set_rx_volume,
};

static int __init stream_provider_init(void)
{
	struct of_phandle_args args;
	struct device_node *node;
	int ret;

	static_assert(sizeof(struct memory_table) == 24);
	static_assert(sizeof(struct map_command) == APR_HDR_SIZE + 25);
	static_assert(sizeof(stream_data) <= PAGE_SIZE);
	static_assert(DEVICE_OFFSET + sizeof(device_data) <= PAGE_SIZE);
	static_assert(sizeof(struct device_command) == APR_HDR_SIZE + 16);
	static_assert(sizeof(stream_columns) == 88);
	static_assert(sizeof(processor_static_columns) == sizeof(stream_columns));
	static_assert(sizeof(processor_dynamic_columns) == 100);
	static_assert(DYNAMIC_OFFSET + sizeof(processor_dynamic_data) <= DATA_SIZE);
	if (processor_calibration > 2 || (processor_calibration && !device_config))
		return -EINVAL;
	if (!arm || PAGE_SIZE != 4096 ||
	    !of_machine_is_compatible("oneplus,instantnoodle"))
		return -EINVAL;
	node = of_find_compatible_node(NULL, NULL, "qcom,q6asm-dais");
	if (!node)
		return -ENODEV;
	ret = of_parse_phandle_with_args(node, "iommus", "#iommu-cells", 0, &args);
	if (ret) {
		of_node_put(node);
		return ret;
	}
	of_node_put(args.np);
	if (args.args_count != 2 || args.args[0] != 0x1801 || args.args[1]) {
		of_node_put(node);
		return -EINVAL;
	}
	audio = of_find_device_by_node(node);
	of_node_put(node);
	if (!audio)
		return -ENODEV;
	ssr_cookie = qcom_register_ssr_notifier("adsp", &audio_notifier);
	if (IS_ERR(ssr_cookie)) {
		ret = PTR_ERR(ssr_cookie);
		goto put_audio;
	}
	ret = q6voice_calibration_register(Q6VOICE_PATH_VOICEMMODE1, &stream_ops);
	if (ret)
		qcom_unregister_ssr_notifier(ssr_cookie, &audio_notifier);
	else
		return 0;
put_audio:
	put_device(&audio->dev);
	return ret;
}

static void __exit stream_provider_exit(void)
{
	/* A live or quarantined path pins this module and prevents removal. */
	WARN_ON(q6voice_calibration_unregister(Q6VOICE_PATH_VOICEMMODE1,
					       &stream_ops));
	qcom_unregister_ssr_notifier(ssr_cookie, &audio_notifier);
	put_device(&audio->dev);
}

module_init(stream_provider_init);
module_exit(stream_provider_exit);
MODULE_DESCRIPTION("OnePlus 8 bounded voice calibration provider");
MODULE_LICENSE("GPL");

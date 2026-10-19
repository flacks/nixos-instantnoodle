// SPDX-License-Identifier: GPL-2.0-only
/* Device PCM taps augment factory processing under separate topology IDs. */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>

#include "q6core.h"

static bool arm;
static bool registered;
module_param(registered, bool, 0444);
MODULE_PARM_DESC(registered, "DSP accepted both in-band PCM tap definitions");
module_param(arm, bool, 0444);
MODULE_PARM_DESC(arm, "Register two separate host PCM topology definitions");

#define PCM_RX_TOPOLOGY 0x1f825001
#define PCM_TX_TOPOLOGY 0x1f825002
#define PCM_RX_MODULE 0x00010f2e
#define PCM_TX_MODULE 0x00010f1e

/* Factory processing order, followed by the corresponding device PCM tap. */
static const __le32 topologies[] = {
	cpu_to_le32(2),
	cpu_to_le32(0), cpu_to_le32(PCM_RX_TOPOLOGY),
	cpu_to_le32(9), cpu_to_le32(12),
	cpu_to_le32(0x00010f20), cpu_to_le32(0x1000b501),
	cpu_to_le32(0x00010ef2), cpu_to_le32(0x00010eea),
	cpu_to_le32(0x00010ee8), cpu_to_le32(0x00010ef5),
	cpu_to_le32(0x00010efa), cpu_to_le32(0x00010ee5),
	cpu_to_le32(0x00010f12), cpu_to_le32(0x00010bfe),
	cpu_to_le32(0x00010ef9), cpu_to_le32(PCM_RX_MODULE),
	cpu_to_le32(0), cpu_to_le32(PCM_TX_TOPOLOGY),
	cpu_to_le32(9), cpu_to_le32(11),
	cpu_to_le32(0x00010f11), cpu_to_le32(0x00010ef7),
	cpu_to_le32(0x00010ef0), cpu_to_le32(0x00010f31),
	cpu_to_le32(0x00010f1b), cpu_to_le32(0x00010ee9),
	cpu_to_le32(0x00010ee7), cpu_to_le32(0x00010f00),
	cpu_to_le32(0x00010ef3), cpu_to_le32(0x00010ef4),
	cpu_to_le32(PCM_TX_MODULE),
};

static int __init pcm_topology_init(void)
{
	int ret;

	if (!arm || !of_machine_is_compatible("oneplus,instantnoodle"))
		return -EPERM;

	ret = q6core_register_topologies(topologies, sizeof(topologies));
	registered = !ret;
	pr_info("OnePlus 8 PCM topology: registration result %d\n", ret);
	return ret;
}

static void __exit pcm_topology_exit(void)
{
	/* Registration copies the in-band data; this module owns no DMA memory. */
	pr_info("OnePlus 8 PCM topology: definitions remain until DSP restart\n");
}

module_init(pcm_topology_init);
module_exit(pcm_topology_exit);
MODULE_DESCRIPTION("OnePlus 8 device host PCM topology definitions");
MODULE_LICENSE("GPL");

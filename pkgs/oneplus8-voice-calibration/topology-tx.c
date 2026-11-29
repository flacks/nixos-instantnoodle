// SPDX-License-Identifier: GPL-2.0-only
/* Diagnostic: one normalized OnePlus 8 ODM single-microphone TX definition, registered in-band. */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>
#include "q6core.h"

static bool arm;
module_param(arm, bool, 0);
MODULE_PARM_DESC(arm, "Permit one in-band topology registration at module load");

/* Instance zero on ADSP; normalized from factory definition version 2. */
static const __le32 topology[] = {
	cpu_to_le32(0x00000001),
	cpu_to_le32(0x00000000),
	cpu_to_le32(0x10000003),
	cpu_to_le32(0x00000009),
	cpu_to_le32(0x0000000a),
	cpu_to_le32(0x00010f11),
	cpu_to_le32(0x00010ef7),
	cpu_to_le32(0x00010ef0),
	cpu_to_le32(0x00010f31),
	cpu_to_le32(0x00010f1b),
	cpu_to_le32(0x00010ee9),
	cpu_to_le32(0x00010ee7),
	cpu_to_le32(0x00010f00),
	cpu_to_le32(0x00010ef3),
	cpu_to_le32(0x00010ef4),
};

static int __init topology_probe_init(void)
{
	int ret;

	if (!arm || !of_machine_is_compatible("oneplus,instantnoodle"))
		return -EPERM;
	ret = q6core_register_topologies(topology, sizeof(topology));
	pr_info("oneplus8 OEM TX topology: id 0x10000003, bytes %zu, result %d\n",
		sizeof(topology), ret);
	return ret;
}

static void __exit topology_probe_exit(void)
{
	/* The DSP copied this in-band definition; there are no DMA resources. */
	pr_info("oneplus8 OEM TX topology: definition remains until DSP restart\n");
}

module_init(topology_probe_init);
module_exit(topology_probe_exit);
MODULE_DESCRIPTION("Bounded OnePlus 8 OEM voice topology diagnostic");
MODULE_LICENSE("GPL");

// SPDX-License-Identifier: GPL-2.0-only
/* Diagnostic: one preserved OnePlus 8 ODM RX definition, registered in-band. */
#include <linux/init.h>
#include <linux/module.h>
#include <linux/of.h>
#include "q6core.h"

static bool arm;
module_param(arm, bool, 0);
MODULE_PARM_DESC(arm, "Permit one in-band topology registration at module load");

/* Definition SHA256: 7902abe6315ce3545abd75eb1ab1f6ea1506d0e3b54eae9d51e7df0b51fd89cc */
static const __le32 topology[] = {
	cpu_to_le32(0x00000001),
	cpu_to_le32(0x00000000),
	cpu_to_le32(0x1000bff2),
	cpu_to_le32(0x00000009),
	cpu_to_le32(0x0000000b),
	cpu_to_le32(0x00010f20),
	cpu_to_le32(0x1000b501),
	cpu_to_le32(0x00010ef2),
	cpu_to_le32(0x00010eea),
	cpu_to_le32(0x00010ee8),
	cpu_to_le32(0x00010ef5),
	cpu_to_le32(0x00010efa),
	cpu_to_le32(0x00010ee5),
	cpu_to_le32(0x00010f12),
	cpu_to_le32(0x00010bfe),
	cpu_to_le32(0x00010ef9),
};

static int __init topology_probe_init(void)
{
	int ret;

	if (!arm || !of_machine_is_compatible("oneplus,instantnoodle"))
		return -EPERM;
	ret = q6core_register_topologies(topology, sizeof(topology));
	pr_info("oneplus8 OEM topology: id 0x1000bff2, bytes %zu, result %d\n",
		sizeof(topology), ret);
	return ret;
}

static void __exit topology_probe_exit(void)
{
	/* The DSP copied this in-band definition; there are no DMA resources. */
	pr_info("oneplus8 OEM topology: definition remains until DSP restart\n");
}

module_init(topology_probe_init);
module_exit(topology_probe_exit);
MODULE_DESCRIPTION("Bounded OnePlus 8 OEM voice topology diagnostic");
MODULE_LICENSE("GPL");

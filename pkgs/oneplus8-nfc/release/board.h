// SPDX-License-Identifier: GPL-2.0
#ifndef OP8_NFC_RELEASE_BOARD_H
#define OP8_NFC_RELEASE_BOARD_H

#ifdef __KERNEL__
#include <linux/of.h>
#include <soc/qcom/cmd-db.h>
#include "pmic.h"
#endif

enum op8_index {
	OP8_RSC, OP8_CLK, OP8_BANK, OP8_USB, OP8_PHY,
	OP8_L12, OP8_S5, OP8_XO, OP8_CLUSTER, OP8_NODES
};

struct op8_board {
	struct device_node *node[OP8_NODES];
};

/* Use only a literal here. Include the terminator and all fallback strings. */
#define OP8_EXACT(node, key, text) op8_pmic_property(node, key, text, sizeof(text))

static bool op8_cell(struct device_node *node, const char *key, u32 expected)
{
	u32 value;
	int len;

	return of_find_property(node, key, &len) && len == 4 &&
	       !of_property_read_u32(node, key, &value) && value == expected;
}

/* The first entry in "phys" has zero argument cells on this board. */
static bool op8_link(struct device_node *node, const char *key, int bytes,
		     struct device_node *target)
{
	struct device_node *ref;
	int len;
	bool match;

	if (!of_find_property(node, key, &len) || len != bytes)
		return false;
	ref = of_parse_phandle(node, key, 0);
	match = ref == target;
	of_node_put(ref);
	return match;
}

static bool op8_clock_tree(struct device_node **n)
{
	/* Big-endian (type, count) pairs for active, sleep, wake and control. */
	static const unsigned char tcs[] = {
		0, 0, 0, 2, 0, 0, 0, 2,
		0, 0, 0, 0, 0, 0, 0, 3,
		0, 0, 0, 1, 0, 0, 0, 3,
		0, 0, 0, 3, 0, 0, 0, 1,
	};

	return OP8_EXACT(n[OP8_RSC], "compatible", "qcom,rpmh-rsc") &&
	       OP8_EXACT(n[OP8_RSC], "label", "apps_rsc") &&
	       op8_cell(n[OP8_RSC], "qcom,drv-id", 2) &&
	       op8_cell(n[OP8_RSC], "qcom,tcs-offset", 0xd00) &&
	       op8_pmic_property(n[OP8_RSC], "qcom,tcs-config", tcs, sizeof(tcs)) &&
	       op8_link(n[OP8_RSC], "power-domains", 4, n[OP8_CLUSTER]) &&
	       op8_cell(n[OP8_CLUSTER], "#power-domain-cells", 0) &&
	       OP8_EXACT(n[OP8_CLK], "compatible", "qcom,sm8250-rpmh-clk") &&
	       op8_cell(n[OP8_CLK], "#clock-cells", 1) &&
	       OP8_EXACT(n[OP8_CLK], "clock-names", "xo") &&
	       op8_link(n[OP8_CLK], "clocks", 4, n[OP8_XO]) &&
	       OP8_EXACT(n[OP8_XO], "compatible", "fixed-clock") &&
	       op8_cell(n[OP8_XO], "#clock-cells", 0) &&
	       op8_cell(n[OP8_XO], "clock-frequency", 38400000) &&
	       OP8_EXACT(n[OP8_XO], "clock-output-names", "xo_board");
}

static bool op8_supply_tree(struct device_node **n)
{
	struct device_node *ldo = n[OP8_L12], *parent = n[OP8_S5];
	int len;

	/* The saved-image preflight separately rejects extra L12A consumers. */
	return OP8_EXACT(n[OP8_USB], "compatible", "qcom,sm8250-dwc3\0qcom,snps-dwc3") &&
	       OP8_EXACT(n[OP8_USB], "phy-names", "usb2-phy\0usb3-phy") &&
	       OP8_EXACT(n[OP8_PHY], "compatible",
			 "qcom,sm8250-usb-hs-phy\0qcom,usb-snps-hs-7nm-phy") &&
	       op8_cell(n[OP8_PHY], "#phy-cells", 0) &&
	       op8_link(n[OP8_USB], "phys", 12, n[OP8_PHY]) &&
	       op8_link(n[OP8_PHY], "vdda18-supply", 4, ldo) &&
	       OP8_EXACT(n[OP8_BANK], "compatible", "qcom,pm8150-rpmh-regulators") &&
	       OP8_EXACT(n[OP8_BANK], "qcom,pmic-id", "a") &&
	       op8_link(n[OP8_BANK], "vdd-l7-l12-l14-l15-supply", 4, parent) &&
	       OP8_EXACT(ldo, "regulator-name", "vreg_l12a_1p8") &&
	       op8_cell(ldo, "regulator-min-microvolt", 1800000) &&
	       op8_cell(ldo, "regulator-max-microvolt", 1800000) &&
	       !of_find_property(ldo, "regulator-always-on", NULL) &&
	       !of_find_property(ldo, "regulator-boot-on", NULL) &&
	       !of_find_property(ldo, "regulator-coupled-with", NULL) &&
	       !of_get_child_count(ldo) &&
	       OP8_EXACT(parent, "regulator-name", "vreg_s5a_1p9") &&
	       op8_cell(parent, "regulator-min-microvolt", 1824000) &&
	       op8_cell(parent, "regulator-max-microvolt", 2040000) &&
	       of_find_property(parent, "regulator-always-on", &len) && !len;
}

#undef OP8_EXACT

static bool op8_vrm(const char *id, u32 addr)
{
	return cmd_db_read_addr(id) == addr && cmd_db_read_slave_id(id) == CMD_DB_HW_VRM;
}

/* Pass a zeroed board and always call op8_board_put, including on failure. */
static int op8_board_get(struct op8_board *b)
{
	static const char *const paths[OP8_NODES] = {
		[OP8_RSC] = "/soc@0/rsc@18200000",
		[OP8_CLK] = "/soc@0/rsc@18200000/clock-controller",
		[OP8_BANK] = "/soc@0/rsc@18200000/regulators-0",
		[OP8_USB] = "/soc@0/usb@a600000",
		[OP8_PHY] = "/soc@0/phy@88e3000",
		[OP8_L12] = "/soc@0/rsc@18200000/regulators-0/ldo12",
		[OP8_S5] = "/soc@0/rsc@18200000/regulators-0/smps5",
		[OP8_XO] = "/clocks/xo-board",
		[OP8_CLUSTER] = "/psci/power-domain-cpu-cluster0",
	};
	int i;

	for (i = 0; i < OP8_NODES; ++i)
		if (b->node[i])
			return -EBUSY;
	if (!of_machine_is_compatible("oneplus,instantnoodle") ||
	    !op8_vrm("lnbclka3", 0x42900) || !op8_vrm("ldoa12", 0x42300) ||
	    !op8_vrm("smpa5", 0x40100))
		return -ENODEV;
	for (i = 0; i < OP8_NODES; ++i) {
		b->node[i] = of_find_node_by_path(paths[i]);
		if (!b->node[i] || !of_device_is_available(b->node[i]))
			return -ENODEV;
	}
	return op8_clock_tree(b->node) && op8_supply_tree(b->node) ? 0 : -ENODEV;
}

static void op8_board_put(struct op8_board *b)
{
	int i;

	for (i = OP8_NODES - 1; i >= 0; --i) {
		of_node_put(b->node[i]);
		b->node[i] = NULL;
	}
}
#endif

// SPDX-License-Identifier: GPL-2.0
/* Exercise the node and command DB checks without binding any devices. */
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint32_t u32;
enum { CMD_DB_HW_VRM = 4 };
struct device_node {
	const char *path;
	int refs;
	bool missing, disabled;
};
struct property {
	int owner;
	const char *key;
	int len;
	const void *data;
	u32 cell;
	int target;
};
static bool of_machine_is_compatible(const char *name);
static struct device_node *of_find_node_by_path(const char *path);
static bool of_device_is_available(struct device_node *node);
static void of_node_put(struct device_node *node);
static struct property *of_find_property(struct device_node *node, const char *key, int *len);
static bool op8_pmic_property(struct device_node *node, const char *key, const void *data, int len);
static int of_property_read_u32(struct device_node *node, const char *key, u32 *value);
static struct device_node *of_parse_phandle(struct device_node *node, const char *key, int index);
static int of_get_child_count(struct device_node *node);
static u32 cmd_db_read_addr(const char *name);
static int cmd_db_read_slave_id(const char *name);

#include "board.h"

static struct device_node nodes[OP8_NODES] = {
	[OP8_RSC].path = "/soc@0/rsc@18200000",
	[OP8_CLK].path = "/soc@0/rsc@18200000/clock-controller",
	[OP8_BANK].path = "/soc@0/rsc@18200000/regulators-0",
	[OP8_USB].path = "/soc@0/usb@a600000",
	[OP8_PHY].path = "/soc@0/phy@88e3000",
	[OP8_L12].path = "/soc@0/rsc@18200000/regulators-0/ldo12",
	[OP8_S5].path = "/soc@0/rsc@18200000/regulators-0/smps5",
	[OP8_XO].path = "/clocks/xo-board",
	[OP8_CLUSTER].path = "/psci/power-domain-cpu-cluster0",
};
static const unsigned char tcs[32] = {
	[3] = 2, [7] = 2, [15] = 3, [19] = 1, [23] = 3, [27] = 3, [31] = 1,
};

#define EXACT(id, key, value) { OP8_##id, key, sizeof(value), value, 0, -1 }
#define CELL(id, key, value) { OP8_##id, key, 4, NULL, value, -1 }
#define LINK(id, key, length, to) { OP8_##id, key, length, NULL, 0, OP8_##to }
static struct property props[] = {
	EXACT(RSC, "compatible", "qcom,rpmh-rsc"),
	EXACT(RSC, "label", "apps_rsc"),
	CELL(RSC, "qcom,drv-id", 2),
	CELL(RSC, "qcom,tcs-offset", 0xd00),
	EXACT(RSC, "qcom,tcs-config", tcs),
	LINK(RSC, "power-domains", 4, CLUSTER),
	CELL(CLUSTER, "#power-domain-cells", 0),
	EXACT(CLK, "compatible", "qcom,sm8250-rpmh-clk"),
	CELL(CLK, "#clock-cells", 1),
	EXACT(CLK, "clock-names", "xo"),
	LINK(CLK, "clocks", 4, XO),
	EXACT(XO, "compatible", "fixed-clock"),
	CELL(XO, "#clock-cells", 0),
	CELL(XO, "clock-frequency", 38400000),
	EXACT(XO, "clock-output-names", "xo_board"),
	EXACT(USB, "compatible", "qcom,sm8250-dwc3\0qcom,snps-dwc3"),
	EXACT(USB, "phy-names", "usb2-phy\0usb3-phy"),
	EXACT(PHY, "compatible", "qcom,sm8250-usb-hs-phy\0qcom,usb-snps-hs-7nm-phy"),
	CELL(PHY, "#phy-cells", 0),
	LINK(USB, "phys", 12, PHY),
	LINK(PHY, "vdda18-supply", 4, L12),
	EXACT(BANK, "compatible", "qcom,pm8150-rpmh-regulators"),
	EXACT(BANK, "qcom,pmic-id", "a"),
	LINK(BANK, "vdd-l7-l12-l14-l15-supply", 4, S5),
	EXACT(L12, "regulator-name", "vreg_l12a_1p8"),
	CELL(L12, "regulator-min-microvolt", 1800000),
	CELL(L12, "regulator-max-microvolt", 1800000),
	EXACT(S5, "regulator-name", "vreg_s5a_1p9"),
	CELL(S5, "regulator-min-microvolt", 1824000),
	CELL(S5, "regulator-max-microvolt", 2040000),
	{ OP8_S5, "regulator-always-on", 0, NULL, 0, -1 },
};
static struct property extra = { OP8_L12, NULL, 0, NULL, 0, -1 };
static bool wrong_board, child;
static struct property *read_error;
static struct { const char *id; u32 addr; int slave; } resources[] = {
	{ "lnbclka3", 0x42900, CMD_DB_HW_VRM },
	{ "ldoa12", 0x42300, CMD_DB_HW_VRM },
	{ "smpa5", 0x40100, CMD_DB_HW_VRM },
};
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))

static bool of_machine_is_compatible(const char *name)
{
	return !wrong_board && !strcmp(name, "oneplus,instantnoodle");
}

static struct device_node *of_find_node_by_path(const char *path)
{
	for (int i = 0; i < OP8_NODES; ++i)
		if (!strcmp(nodes[i].path, path) && !nodes[i].missing) {
			nodes[i].refs++;
			return &nodes[i];
		}
	return NULL;
}

static bool of_device_is_available(struct device_node *node)
{
	assert(node && node->refs);
	return !node->disabled;
}

static void of_node_put(struct device_node *node)
{
	if (node)
		assert(node->refs-- > 0);
}

static struct property *of_find_property(struct device_node *node, const char *key, int *len)
{
	assert(node && node->refs);
	for (size_t i = 0; i <= COUNT(props); i++) {
		struct property *p = i < COUNT(props) ? &props[i] : &extra;

		if (p->key && &nodes[p->owner] == node && !strcmp(p->key, key)) {
			if (len)
				*len = p->len;
			return p;
		}
	}
	return NULL;
}

static bool op8_pmic_property(struct device_node *n, const char *key, const void *data, int len)
{
	struct property *p = of_find_property(n, key, NULL);

	return p && p->len == len && p->data && !memcmp(data, p->data, len);
}

static int of_property_read_u32(struct device_node *node, const char *key, u32 *value)
{
	struct property *p = of_find_property(node, key, NULL);

	assert(p && !p->data && p->target < 0);
	if (p == read_error)
		return -EINVAL;
	*value = p->cell;
	return 0;
}

static struct device_node *of_parse_phandle(struct device_node *node, const char *key, int index)
{
	struct property *p = of_find_property(node, key, NULL);

	assert(p && p->target >= 0 && !index);
	if (p == read_error)
		return NULL;
	nodes[p->target].refs++;
	return &nodes[p->target];
}

static int of_get_child_count(struct device_node *node)
{
	assert(node == &nodes[OP8_L12] && node->refs);
	return child;
}

static u32 cmd_db_read_addr(const char *name)
{
	for (size_t i = 0; i < COUNT(resources); i++)
		if (!strcmp(name, resources[i].id))
			return resources[i].addr;
	return 0;
}

static int cmd_db_read_slave_id(const char *name)
{
	for (size_t i = 0; i < COUNT(resources); i++)
		if (!strcmp(name, resources[i].id))
			return resources[i].slave;
	return 0;
}

static int cases;

static void check(int expected)
{
	struct op8_board board = {};

	assert(op8_board_get(&board) == expected);
	for (int i = 0; i < OP8_NODES; ++i) {
		if (!expected)
			assert(board.node[i] == &nodes[i]);
		assert(nodes[i].refs == !!board.node[i]);
	}
	if (!expected)
		assert(op8_board_get(&board) == -EBUSY);
	op8_board_put(&board);
	for (int i = 0; i < OP8_NODES; ++i)
		assert(!board.node[i] && !nodes[i].refs);
	cases++;
}

int main(void)
{
	static const char *const banned[] = {
		"regulator-always-on", "regulator-boot-on", "regulator-coupled-with"
	};
	unsigned char damaged[128];

	check(0);
	wrong_board = true;
	check(-ENODEV);
	wrong_board = false;
	for (int i = 0; i < OP8_NODES; i++) {
		nodes[i].missing = true;
		check(-ENODEV);
		nodes[i].missing = false;
		nodes[i].disabled = true;
		check(-ENODEV);
		nodes[i].disabled = false;
	}
	for (size_t i = 0; i < COUNT(resources); i++) {
		resources[i].addr++;
		check(-ENODEV);
		resources[i].addr--;
		resources[i].slave--;
		check(-ENODEV);
		resources[i].slave++;
	}
	for (size_t i = 0; i < COUNT(props); i++) {
		struct property *p = &props[i], original = *p;

		p->key = NULL;
		check(-ENODEV);
		*p = original;
		p->len++;
		check(-ENODEV);
		*p = original;
		if (p->data) {
			assert(p->len > 0 && (size_t)p->len <= sizeof(damaged));
			memcpy(damaged, p->data, p->len);
			damaged[p->len - 1] ^= 1;
			p->data = damaged;
			check(-ENODEV);
		} else if (p->len) {
			read_error = p;
			check(-ENODEV);
			read_error = NULL;
			if (p->target >= 0)
				p->target = OP8_RSC;
			else
				p->cell++;
			check(-ENODEV);
		}
		*p = original;
	}
	for (size_t i = 0; i < COUNT(banned); i++) {
		extra.key = banned[i];
		check(-ENODEV);
	}
	extra.key = NULL;
	child = true;
	check(-ENODEV);
	child = false;
	check(0);
	printf("Board topology and reference cleanup passed %d cases\n", cases);
	return 0;
}

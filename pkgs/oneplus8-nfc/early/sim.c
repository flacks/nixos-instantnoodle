// SPDX-License-Identifier: GPL-2.0-only
/* Host test of the exact diagnostic hunk, using no hardware or kernel headers. */
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef NDEBUG
#error "The simulator requires assertions"
#endif

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define IORESOURCE_MEM 0x200
typedef uint32_t u32;
/* The host model counts only nonnegative probe attempts. */
typedef unsigned int atomic_t;
#define ATOMIC_INIT(n) (n)
static unsigned int atomic_inc_return(atomic_t *n) { return ++*n; }

struct device { const char *of_node; };
struct platform_device { struct device dev; };
struct resource { unsigned long start, size; };
struct msm_pingroup {
	unsigned int tile, ctl_reg, io_reg, nfuncs, mux_bit, oe_bit, drv_bit;
	unsigned int in_bit, out_bit, pull_bit, egpio_present, egpio_enable;
};
struct msm_pinctrl_soc_data {
	const char **tiles;
	unsigned int ntiles, ngpios, ngroups;
	const struct msm_pingroup *groups;
};
struct msm_pinctrl {
	const struct msm_pinctrl_soc_data *soc;
	void *regs[3];
};

static const unsigned int order[] = {7, 83, 110, 111};
static struct platform_device device;
static struct resource north;
static const char *machine, *tiles[3];
static struct msm_pingroup groups[184];
static struct msm_pinctrl_soc_data soc;
static struct msm_pinctrl first, retry, *current;
static bool present;
static unsigned int reads, records;

static void setup(void)
{
	machine = "oneplus,instantnoodle";
	device.dev.of_node = "qcom,sm8250-pinctrl";
	present = true;
	north = (struct resource){0x0f900000, 0x300000};
	tiles[0] = "west";
	tiles[1] = "south";
	tiles[2] = "north";
	soc = (struct msm_pinctrl_soc_data){tiles, 3, 181, ARRAY_SIZE(groups), groups};
	first = (struct msm_pinctrl){.soc = &soc, .regs = {[2] = &north}};
	current = &first;
	for (unsigned int i = 0; i < ARRAY_SIZE(order); i++) {
		unsigned int pin = order[i];
		groups[pin] = (struct msm_pingroup){
			.tile = 2, .ctl_reg = pin * 4096, .io_reg = pin * 4096 + 4,
			.nfuncs = 10, .mux_bit = 2, .oe_bit = 9, .drv_bit = 6,
			.in_bit = 0, .out_bit = 1, .pull_bit = 0,
			.egpio_present = 11, .egpio_enable = 12,
		};
	}
}

static bool of_machine_is_compatible(const char *s) { return !strcmp(machine, s); }
static bool of_device_is_compatible(const char *node, const char *s)
{
	return !strcmp(node, s);
}

static struct resource *platform_get_resource_byname(struct platform_device *pdev,
						     unsigned int type, const char *name)
{
	assert(pdev == &device && type == IORESOURCE_MEM && !strcmp(name, "north"));
	return present ? &north : NULL;
}

static unsigned long resource_size(const struct resource *res) { return res->size; }

/* Each line must follow exactly four CTL/IO pairs, strictly in pin order. */
static u32 sample(struct msm_pinctrl *p, const struct msm_pingroup *g, bool io)
{
	unsigned int pin;

	assert(current && p == current && records < 2 && reads < 8);
	assert(io == (reads % 2));
	pin = order[reads / 2];
	assert(g == &groups[pin]);
	reads++;
	return io ? (pin == 83) : (pin == 83 ? 3 : 1);
}

#define msm_readl_ctl(p, g) sample((p), (g), false)
#define msm_readl_io(p, g) sample((p), (g), true)
#define dev_info(devptr, ...) do { \
	assert((devptr) == &device.dev && reads == 8 && records < 2); \
	records++; \
	reads = 0; \
	printf(__VA_ARGS__); \
} while (0)

#include "sample.inc"

/* Every gate precedes even the first register access in both phases. */
#define REJECT(field, bad) do { \
	setup(); \
	(field) = (bad); \
	current = NULL; \
	assert(op8_nfc_sample(&device, &first, 0) == 0); \
	assert(op8_nfc_sample(&device, &first, 1) == 0); \
	assert(!reads && !records); \
} while (0)

int main(void)
{
	unsigned int attempt;

	REJECT(machine, "qcom,kona");
	REJECT(device.dev.of_node, "qcom,other-pinctrl");
	REJECT(soc.tiles, NULL);
	REJECT(soc.ntiles, 2);
	REJECT(tiles[2], "west");
	REJECT(soc.ngpios, 180);
	REJECT(soc.ngroups, 180);
	REJECT(first.regs[2], NULL);
	REJECT(present, false);
	REJECT(north.start, 0x0f500000);
	REJECT(north.size, 0x2fffff);
	for (unsigned int i = 0; i < ARRAY_SIZE(order); i++) {
		struct msm_pingroup *g = &groups[order[i]];

		REJECT(g->tile, 0);
		REJECT(g->ctl_reg, 0);
		REJECT(g->io_reg, 4);
		REJECT(g->nfuncs, 9);
		REJECT(g->mux_bit, 3);
		REJECT(g->oe_bit, 8);
		REJECT(g->drv_bit, 5);
		REJECT(g->in_bit, 1);
		REJECT(g->out_bit, 0);
		REJECT(g->pull_bit, 1);
		REJECT(g->egpio_present, 12);
		REJECT(g->egpio_enable, 11);
	}

	setup();
	attempt = op8_nfc_sample(&device, &first, 0);
	assert(attempt == 1 && !reads && records == 1);

	/* Simulate missing wakeup parent. Only the second probe finishes. */
	retry = first;
	current = NULL;
	attempt = op8_nfc_sample(&device, &retry, 0);
	assert(attempt == 2 && !reads && records == 1);
	current = &retry;
	assert(op8_nfc_sample(&device, &retry, attempt) == 2);
	assert(!reads && records == 2);
	return 0;
}

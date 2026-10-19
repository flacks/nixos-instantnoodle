// SPDX-License-Identifier: GPL-2.0-only
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint64_t u64;
#define MIPI_DSI_MODE_LPM 1UL
#define MIPI_DCS_WRITE_CONTROL_DISPLAY 0x53
#define CAP_SYS_ADMIN 21
#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define container_of(p, t, m) ((t *)((char *)(p) - offsetof(t, m)))
#define to_delayed_work(p) container_of(p, struct delayed_work, work)
#define time_before(a, b) ((long)((a) - (b)) < 0)
#define msecs_to_jiffies(n) (n)
#define dev_err(dev, ...) ((void)(dev), ++errors)

struct device {
	int unused;
};
struct drm_panel {
	int unused;
};
struct drm_dsc_config {
	int unused;
};
struct gpio_desc {
	int unused;
};
struct regulator_bulk_data {
	int unused;
};
struct mutex {
	bool held;
};
struct work_struct {
	int unused;
};
struct delayed_work {
	struct work_struct work;
	bool pending;
	unsigned long due;
};
struct dentry {
	int unused;
};
struct mipi_dsi_device {
	struct device dev;
	unsigned long mode_flags;
	void *data;
};
struct backlight_device {
	struct mipi_dsi_device *data;
	u16 brightness;
};
struct transfer {
	unsigned int command, value;
};
static struct transfer transfers[64];
static unsigned int transfer_count, errors, reset_count;
static uint64_t fail_mask;
static bool admin = true, debug_removed;
static unsigned long jiffies;
static void *system_wq;
static struct mutex *dsi_lock;
static u16 hardware_brightness;

static void mutex_lock(struct mutex *m)
{
	assert(!m->held);
	m->held = true;
}
static void mutex_unlock(struct mutex *m)
{
	assert(m->held);
	m->held = false;
}
static void lockdep_assert_held(struct mutex *m)
{
	assert(m->held);
}
static bool capable(int cap)
{
	assert(cap == CAP_SYS_ADMIN);
	return admin;
}
static void msleep(unsigned int ms)
{
	jiffies += ms;
}
static void usleep_range(unsigned int min, unsigned int max)
{
	assert(min == 16000 && max == 17000);
	jiffies += min / 1000;
}
static int tx(struct mipi_dsi_device *dsi, unsigned int command, unsigned int value)
{
	assert(dsi_lock->held);
	assert(!(dsi->mode_flags & MIPI_DSI_MODE_LPM));
	assert(transfer_count < ARRAY_SIZE(transfers));
	transfers[transfer_count++] = (struct transfer){ command, value };
	return fail_mask & (UINT64_C(1) << (transfer_count - 1)) ? -EIO : 0;
}
static int mipi_dsi_dcs_write(struct mipi_dsi_device *dsi, int command, const void *p, size_t n)
{
	assert(n == 1 && command == MIPI_DCS_WRITE_CONTROL_DISPLAY);
	return tx(dsi, command, *(const u8 *)p);
}
static int mipi_dsi_dcs_set_display_brightness_large(struct mipi_dsi_device *dsi, u16 value)
{
	int ret = tx(dsi, 0x51, value);
	if (!ret)
		hardware_brightness = value;
	return ret;
}
static int mipi_dsi_dcs_get_display_brightness_large(struct mipi_dsi_device *dsi, u16 *value)
{
	*value = hardware_brightness;
	return 0;
}
static void mod_delayed_work(void *queue, struct delayed_work *work, unsigned long delay)
{
	work->pending = true;
	work->due = jiffies + delay;
}
static void cancel_delayed_work(struct delayed_work *work)
{
	work->pending = false;
}
static void cancel_delayed_work_sync(struct delayed_work *work)
{
	assert(debug_removed && !dsi_lock->held);
	work->pending = false;
}
static void debugfs_remove_recursive(struct dentry *dentry)
{
	debug_removed = true;
}
static void *bl_get_data(struct backlight_device *bl)
{
	return bl->data;
}
static void *mipi_dsi_get_drvdata(struct mipi_dsi_device *dsi)
{
	return dsi->data;
}
static u16 backlight_get_brightness(struct backlight_device *bl)
{
	return bl->brightness;
}
static void gpiod_set_value_cansleep(struct gpio_desc *gpio, int value)
{
	assert(value == 1);
	reset_count++;
}
static int regulator_bulk_disable(unsigned int count, struct regulator_bulk_data *supplies)
{
	assert(count == 3);
	return 0;
}
struct samsung_amb655uv01;
static struct samsung_amb655uv01 *to_samsung_amb655uv01(struct drm_panel *panel);
static int samsung_amb655uv01_off(struct samsung_amb655uv01 *ctx);
/* PANEL_SOURCE */
static struct samsung_amb655uv01 *to_samsung_amb655uv01(struct drm_panel *panel)
{
	return container_of(panel, struct samsung_amb655uv01, panel);
}
static int samsung_amb655uv01_off(struct samsung_amb655uv01 *ctx)
{
	return 0;
}

static struct samsung_amb655uv01 ctx;
static struct mipi_dsi_device dsi;
static struct backlight_device bl;
#define request(v) samsung_amb655uv01_hbm_set(&ctx, v)
#define update() samsung_amb655uv01_bl_update_status(&bl)
#define actual() samsung_amb655uv01_bl_get_brightness(&bl)
static void fresh(void)
{
	memset(&ctx, 0, sizeof(ctx));
	memset(transfers, 0, sizeof(transfers));
	dsi = (struct mipi_dsi_device){ .mode_flags = MIPI_DSI_MODE_LPM | 0x10, .data = &ctx };
	bl = (struct backlight_device){ .data = &dsi, .brightness = 400 };
	ctx.dsi = &dsi;
	ctx.prepared = true;
	ctx.normal_brightness = hardware_brightness = 400;
	dsi_lock = &ctx.dsi_lock;
	fail_mask = 0;
	transfer_count = errors = reset_count = 0;
	admin = true;
	debug_removed = false;
	jiffies = 100;
}
static void check_tx(unsigned int n, unsigned int command, unsigned int value)
{
	assert(n < transfer_count);
	assert(transfers[n].command == command && transfers[n].value == value);
	assert(dsi.mode_flags == (MIPI_DSI_MODE_LPM | 0x10));
}
static void expire(void)
{
	jiffies = ctx.hbm_deadline;
	ctx.hbm_timeout.pending = false;
	samsung_amb655uv01_hbm_timeout(&ctx.hbm_timeout.work);
}
int main(void)
{
	u64 state;
	unsigned long due;

	fresh();
	admin = false;
	assert(request(1) == -EPERM && transfer_count == 0);
	admin = true;
	assert(request(2) == -EINVAL && transfer_count == 0);
	ctx.prepared = false;
	assert(request(1) == -EHOSTDOWN && transfer_count == 0);
	ctx.prepared = true;
	ctx.normal_brightness = 0;
	assert(request(1) == -EHOSTDOWN && transfer_count == 0);

	fresh();
	assert(request(1) == 0 && ctx.hbm_active);
	check_tx(0, 0x53, 0xe0);
	check_tx(1, 0x51, 0x0f60);
	assert(ctx.hbm_timeout.pending && ctx.hbm_timeout.due == 2134);
	assert(actual() == 400 && hardware_brightness == 3936);
	assert(samsung_amb655uv01_hbm_get(&ctx, &state) == 0 && state == 1);
	due = ctx.hbm_timeout.due;
	jiffies += 50;
	assert(request(1) == -EBUSY && ctx.hbm_timeout.due == due && transfer_count == 2);
	bl.brightness = 123;
	assert(update() == 0 && transfer_count == 2 && actual() == 123);
	expire();
	assert(!ctx.hbm_active && !ctx.hbm_timeout.pending && hardware_brightness == 123);
	check_tx(2, 0x51, 123);
	check_tx(3, 0x53, 0x20);
	assert(request(0) == 0 && transfer_count == 4);

	fresh();
	assert(request(1) == 0);
	bl.brightness = 0;
	assert(update() == 0 && !ctx.hbm_active && !ctx.hbm_timeout.pending);
	check_tx(2, 0x51, 0);
	check_tx(3, 0x53, 0x20);
	assert(hardware_brightness == 0);

	/* A stale worker must not prematurely terminate a newer request. */
	fresh();
	assert(request(1) == 0 && request(0) == 0 && request(1) == 0);
	due = ctx.hbm_deadline;
	samsung_amb655uv01_hbm_timeout(&ctx.hbm_timeout.work);
	assert(ctx.hbm_active && ctx.hbm_timeout.pending && ctx.hbm_timeout.due == due);
	expire();
	assert(!ctx.hbm_active);

	/* Fail either enable transfer: attempt both restoration transfers. */
	for (unsigned int failure = 0; failure < 2; failure++) {
		fresh();
		fail_mask = UINT64_C(1) << failure;
		assert(request(1) == -EIO && !ctx.hbm_active && !ctx.hbm_timeout.pending);
		check_tx(transfer_count - 2, 0x51, 400);
		check_tx(transfer_count - 1, 0x53, 0x20);
	}

	/* Restoration errors stay visible, reject reentry, and allow cleanup. */
	for (unsigned int failure = 2; failure < 4; failure++) {
		fresh();
		assert(request(1) == 0);
		fail_mask = UINT64_C(1) << failure;
		expire();
		assert(ctx.hbm_active && errors == 1 && transfer_count == 4);
		assert(request(1) == -EBUSY);
		fail_mask = 0;
		assert(request(0) == 0 && !ctx.hbm_active);
	}

	fresh();
	fail_mask = 7; /* Enable fails and its first restoration also fails. */
	assert(request(1) == -EIO && ctx.hbm_active && ctx.hbm_timeout.pending);
	fail_mask = 0;
	expire();
	assert(!ctx.hbm_active && hardware_brightness == 400);

	fresh();
	assert(request(1) == 0);
	assert(samsung_amb655uv01_unprepare(&ctx.panel) == 0);
	assert(!ctx.prepared && !ctx.hbm_active && !ctx.hbm_timeout.pending && reset_count == 1);
	bl.brightness = 250;
	assert(update() == 0 && ctx.normal_brightness == 250 && transfer_count == 2);
	assert(actual() == 250);
	assert(request(1) == -EHOSTDOWN);
	samsung_amb655uv01_hbm_timeout(&ctx.hbm_timeout.work);
	assert(transfer_count == 2);
	samsung_amb655uv01_hbm_cleanup(&ctx);
	assert(debug_removed && ctx.hbm_debugfs == NULL);
	puts("Panel illumination state transitions passed");
	return 0;
}

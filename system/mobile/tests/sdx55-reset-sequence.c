/* SPDX-License-Identifier: GPL-2.0 */
/* Fault injection around the actual driver-owned diagnostic callbacks. */
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>

typedef uint8_t u8;
typedef uint32_t u32;
#define CAP_SYS_ADMIN 1
struct device_attribute {};
struct gpio_desc { int value; };
struct device { void *driver, *data; pthread_mutex_t lock; };
struct platform_device { struct device dev; };
struct device_node { int kind; };
struct spmi_controller { int nr; };
struct spmi_device { int usid; struct spmi_controller *ctrl; };
struct instantnoodle_sdx55 {
	struct gpio_desc *ap2mdm_status, *ap2mdm_errfatal;
	pthread_mutex_t reset_lock;
	bool reset_attempted;
};
static struct gpio_desc status_gpio, error_gpio;
static struct instantnoodle_sdx55 state;
static struct platform_device host;
static struct device lifecycle;
static struct device_node host_node = { 1 }, parent_node = { 2 };
static struct spmi_controller controller;
static struct spmi_device parent, modem;
static bool privileged, board, pci_present, host_locked, pci_locked;
static bool bad_host, missing_host, missing_parent, bad_identity;
static int host_refs, parent_refs, modem_refs, node_refs;
static int fail_write, writes, read_failure, low_failure, high_failure;
static int wrong_low, wrong_high;
static unsigned int elapsed_us, final_write_us;
static char events[64];
static size_t events_length;
static void event(char value)
{
	assert(events_length + 1 < sizeof(events));
	events[events_length++] = value;
	events[events_length] = '\0';
}
static void mutex_lock(pthread_mutex_t *mutex) { assert(!pthread_mutex_lock(mutex)); }
static void mutex_unlock(pthread_mutex_t *mutex) { assert(!pthread_mutex_unlock(mutex)); }
static bool capable(int capability) { assert(capability == CAP_SYS_ADMIN); return privileged; }
static bool sysfs_streq(const char *buf, const char *value)
{
	size_t length = strlen(value);

	return !strncmp(buf, value, length) &&
		(!buf[length] || (buf[length] == '\n' && !buf[length + 1]));
}
static bool of_machine_is_compatible(const char *value)
{
	assert(!strcmp(value, "oneplus,instantnoodle"));
	return board;
}
static void *dev_get_drvdata(struct device *dev) { assert(dev == &lifecycle); return dev->data; }
static struct device_node *of_find_node_by_path(const char *path)
{
	struct device_node *node;
	if (!strcmp(path, "/soc@0/pcie@1c10000"))
		node = missing_host ? NULL : &host_node;
	else {
		assert(!strcmp(path, "/soc@0/spmi@c440000/pmic@0"));
		node = missing_parent ? NULL : &parent_node;
	}
	if (node)
		node_refs++;
	return node;
}
static bool of_device_is_compatible(struct device_node *node, const char *value)
{
	assert(node == &host_node && !strcmp(value, "qcom,pcie-sm8250"));
	return !bad_host;
}
static int of_property_read_u32(struct device_node *node, const char *name, u32 *out)
{
	assert(node == &host_node && !strcmp(name, "linux,pci-domain"));
	*out = 2;
	return 0;
}
static void of_node_put(struct device_node *node) { assert(node && node_refs > 0); node_refs--; }
static struct platform_device *of_find_device_by_node(struct device_node *node)
{
	assert(node == &host_node);
	host_refs++;
	return &host;
}
static void device_lock(struct device *dev)
{
	assert(dev == &host.dev);
	mutex_lock(&dev->lock);
	assert(!host_locked && !pci_locked);
	host_locked = true;
}
static void device_unlock(struct device *dev)
{
	assert(dev == &host.dev && host_locked && !pci_locked);
	host_locked = false;
	mutex_unlock(&dev->lock);
}
static void pci_lock_rescan_remove(void) { assert(host_locked && !pci_locked); pci_locked = true; }
static void pci_unlock_rescan_remove(void) { assert(host_locked && pci_locked); pci_locked = false; }
static void *pci_find_bus(int domain, int bus)
{
	assert(host_locked && pci_locked && domain == 2 && bus == 0);
	return pci_present ? &host : NULL;
}
static void put_device(struct device *dev) { assert(dev == &host.dev && host_refs > 0); host_refs--; }
static struct spmi_device *spmi_find_device_by_of_node(struct device_node *node)
{
	assert(node == &parent_node && pci_locked);
	parent_refs++;
	return &parent;
}
static struct spmi_device *spmi_device_alloc(struct spmi_controller *ctrl)
{
	assert(ctrl == &controller && pci_locked && !modem_refs);
	modem.ctrl = ctrl;
	modem_refs++;
	return &modem;
}
static void spmi_device_put(struct spmi_device *dev)
{
	if (dev == &modem) { assert(modem_refs == 1); modem_refs--; }
	else { assert(dev == &parent && parent_refs == 1); parent_refs--; }
}
static int spmi_ext_register_readl(struct spmi_device *dev, unsigned int address, u8 *buf, size_t len)
{
	assert(dev == &modem && modem.usid == 8 && pci_locked && host_locked && len == 8);
	assert(!state.reset_attempted && !writes);
	if (read_failure)
		return -EIO;
	memset(buf, 0, len);
	if (address == 0x0100) { buf[4] = bad_identity ? 0 : 0x51; buf[5] = 0x2a; }
	else { assert(address == 0x0800); buf[4] = 1; buf[5] = 4; }
	return 0;
}
static int gpiod_get_value_cansleep(struct gpio_desc *gpio)
{
	assert(host_locked && pci_locked);
	if (gpio == &error_gpio)
		return error_gpio.value;
	assert(gpio == &status_gpio);
	if (!status_gpio.value && wrong_low)
		return 1;
	if (status_gpio.value && wrong_high && writes)
		return 0;
	return status_gpio.value;
}
static int gpiod_direction_output(struct gpio_desc *gpio, int value)
{
	assert(gpio == &status_gpio && state.reset_attempted && host_locked && pci_locked);
	event(value ? 'H' : 'L');
	if (value && high_failure)
		return -EIO;
	if (!value && low_failure)
		return -EIO;
	status_gpio.value = value;
	return 0;
}
static int spmi_ext_register_writel(struct spmi_device *dev, unsigned int address, const u8 *value, size_t len)
{
	static const unsigned int addresses[] = { 0x0863, 0x0862, 0x0863, 0x0864 };
	static const u8 values[] = { 0, 1, 0x80, 0xa5 };
	assert(dev == &modem && len == 1 && host_locked && pci_locked && state.reset_attempted);
	assert(status_gpio.value == 0 && error_gpio.value == 0);
	assert(writes < 8 && address == addresses[writes % 4] &&
	       *value == values[writes % 4]);
	if (writes == 4)
		assert(elapsed_us - final_write_us >= 150000);
	writes++;
	event('0' + writes);
	if (writes == fail_write)
		return -EIO;
	if (writes == 4 || writes == 8)
		final_write_us = elapsed_us;
	return 0;
}
static void usleep_range(unsigned int low, unsigned int high)
{
	assert(low == 500 && high == 600 && writes % 2 == 1);
	elapsed_us += low;
	event('u');
}
static void msleep(unsigned int ms)
{
	assert(ms == 150 && (writes == 4 || writes == 8) &&
	       elapsed_us == final_write_us);
	elapsed_us += 1000 * ms;
	event('d');
}
#define dev_info(dev, ...) do { assert((dev) == &lifecycle); } while (0)

/* DRIVER FUNCTIONS */

static void fixture(void)
{
	assert(!host_refs && !parent_refs && !modem_refs && !node_refs);
	assert(!host_locked && !pci_locked);
	status_gpio.value = 1;
	error_gpio.value = 0;
	state.reset_attempted = false;
	state.ap2mdm_status = &status_gpio;
	state.ap2mdm_errfatal = &error_gpio;
	lifecycle.data = &state;
	parent.ctrl = &controller;
	parent.usid = controller.nr = 0;
	host.dev.driver = NULL;
	privileged = board = true;
	pci_present = bad_host = missing_host = missing_parent = bad_identity = false;
	fail_write = writes = read_failure = low_failure = high_failure = 0;
	wrong_low = wrong_high = 0;
	elapsed_us = final_write_us = events_length = 0;
	memset(events, 0, sizeof(events));
}
static ssize_t request(void) { return warm_reset_once_store(&lifecycle, NULL, "1\n", 2); }
static void *thread_request(void *result) { *(ssize_t *)result = request(); return NULL; }
static ssize_t power_cycle(void)
{
	return warm_reset_once_store(&lifecycle, NULL, "power-cycle\n", 12);
}
static void *thread_power_cycle(void *result)
{
	*(ssize_t *)result = power_cycle();
	return NULL;
}
static void released(void)
{
	assert(!host_refs && !parent_refs && !modem_refs && !node_refs);
	assert(!host_locked && !pci_locked);
}
int main(void)
{
	static const char * const invalid_requests[] = {
		"2", "power-cycle-extra", "power-cycle\n\n", "power-cycle "
	};
	pthread_t a, b;
	ssize_t first, second;
	assert(!pthread_mutex_init(&state.reset_lock, NULL));
	assert(!pthread_mutex_init(&host.dev.lock, NULL));
	fixture();
	assert(request() == 2 && state.reset_attempted && status_gpio.value == 1);
	assert(!strcmp(events, "L1u23u4dH") && elapsed_us - final_write_us >= 150000);
	assert(request() == -EALREADY && writes == 4);
	released();
	for (int i = 1; i <= 4; i++) {
		fixture(); fail_write = i;
		assert(request() == -EIO && state.reset_attempted && writes == i);
		assert(status_gpio.value == 0 && !strchr(events, 'H') && !strchr(events, 'd'));
		assert(request() == -EALREADY && writes == i);
		released();
	}
	fixture(); low_failure = 1; assert(request() == -EIO && state.reset_attempted && writes == 0); released();
	fixture(); wrong_low = 1; assert(request() == -EIO && state.reset_attempted && writes == 0); released();
	fixture(); high_failure = 1; assert(request() == -EIO && state.reset_attempted && status_gpio.value == 0); released();
	fixture(); wrong_high = 1; assert(request() == -EIO && state.reset_attempted); released();
	fixture(); host.dev.driver = &host; assert(request() == -EBUSY && !state.reset_attempted); released();
	fixture(); pci_present = true; assert(request() == -EBUSY && !state.reset_attempted); released();
	fixture(); bad_identity = true; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); read_failure = 1; assert(request() == -EIO && !state.reset_attempted); released();
	fixture(); missing_host = true; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); missing_parent = true; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); bad_host = true; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); parent.usid = 1; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); controller.nr = 1; assert(request() == -ENODEV && !state.reset_attempted); released();
	fixture(); error_gpio.value = 1; assert(request() == -EBUSY && !state.reset_attempted); released();
	fixture(); error_gpio.value = -EIO; assert(request() == -EIO && !state.reset_attempted); released();
	fixture(); privileged = false; assert(request() == -EPERM && !events_length); released();
	fixture(); board = false; assert(request() == -ENODEV && !events_length); released();
	fixture(); assert(warm_reset_once_store(&lifecycle, NULL, "0", 1) == -EINVAL && !events_length); released();
	fixture();
	assert(!pthread_create(&a, NULL, thread_request, &first));
	assert(!pthread_create(&b, NULL, thread_request, &second));
	assert(!pthread_join(a, NULL) && !pthread_join(b, NULL));
	assert((first == 2 && second == -EALREADY) || (second == 2 && first == -EALREADY));
	assert(writes == 4 && !strcmp(events, "L1u23u4dH"));
	released();
	fixture();
	assert(power_cycle() == 12 && state.reset_attempted && status_gpio.value == 1);
	assert(writes == 8 && !strcmp(events, "L1u23u4d5u67u8dH"));
	assert(elapsed_us - final_write_us >= 150000);
	assert(request() == -EALREADY && power_cycle() == -EALREADY);
	released();
	for (int i = 1; i <= 8; i++) {
		fixture();
		fail_write = i;
		assert(power_cycle() == -EIO && state.reset_attempted && writes == i);
		assert(status_gpio.value == 0 && !strchr(events, 'H'));
		assert(request() == -EALREADY && power_cycle() == -EALREADY);
		released();
	}
	fixture();
	assert(request() == 2 && power_cycle() == -EALREADY && writes == 4);
	released();
	for (size_t i = 0; i < sizeof(invalid_requests) / sizeof(invalid_requests[0]); i++) {
		const char *value = invalid_requests[i];

		fixture();
		assert(warm_reset_once_store(&lifecycle, NULL, value, strlen(value)) == -EINVAL);
		assert(!state.reset_attempted && !events_length);
		released();
	}
	fixture();
	assert(!pthread_create(&a, NULL, thread_request, &first));
	assert(!pthread_create(&b, NULL, thread_power_cycle, &second));
	assert(!pthread_join(a, NULL) && !pthread_join(b, NULL));
	assert((first == 2 && second == -EALREADY && writes == 4) ||
	       (second == 12 && first == -EALREADY && writes == 8));
	released();
	puts("PASS: single and two-reset ordering, partial failures and shared admission");
	return 0;
}

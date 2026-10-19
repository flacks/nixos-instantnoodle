#!/usr/bin/env python3
"""Exercise input ownership and immediate runtime suspend in the real driver."""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile

helper = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_name("test-driver.py")
spec = importlib.util.spec_from_file_location("driver_tests", helper)
driver_tests = importlib.util.module_from_spec(spec)
spec.loader.exec_module(driver_tests)
source = Path(sys.argv[1]).read_text()
code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <sys/types.h>
typedef uint8_t u8;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define S6SY761_SENSE_ON 0x10
#define S6SY761_SENSE_OFF 0x11
#define S6SY761_WAKEUP_GESTURE_MODE 0x39
#define S6SY761_APPLICATION_MODE 0xe4
#define S6SY761_APP_NORMAL 0
#define S6SY761_APP_LOW_POWER 1
#define S6SY761_APP_SLEEP 4
#define MT_TOOL_FINGER 0
struct device { int unused; };
struct device_attribute { int unused; };
struct input_dev { int unused; };
struct i2c_client { struct device dev; int irq; };
struct s6sy761_data {
    struct i2c_client *client;
    struct input_dev *input, *gesture_input;
    unsigned int sensing_users;
    int mode_lock;
    u8 gesture_mode, tx_channel;
};
static struct i2c_client client;
static struct input_dev touch, gesture;
static struct s6sy761_data state;
static int refs, power, locks, irq_disabled, sensing, sense_writes;
static int fail_sense, pm_error;
static void *dev_get_drvdata(struct device *dev) { (void)dev; return &state; }
static void *input_get_drvdata(struct input_dev *dev) { (void)dev; return &state; }
static int s6sy761_runtime_suspend(struct device *dev);
static int s6sy761_runtime_resume(struct device *dev);
static int pm_runtime_resume_and_get(struct device *dev) {
    if (pm_error) return pm_error;
    if (!refs) assert(s6sy761_runtime_resume(dev) == 0);
    refs++;
    return 0;
}
static void pm_runtime_put(struct device *dev) {
    assert(refs > 0);
    if (!--refs) assert(s6sy761_runtime_suspend(dev) == 0);
}
static void mutex_lock(int *m) { (void)m; assert(!locks); locks++; }
static void mutex_unlock(int *m) { (void)m; assert(locks == 1); locks--; }
static int i2c_smbus_write_byte(struct i2c_client *c, int cmd) {
    (void)c; sense_writes++;
    if (fail_sense) return -EIO;
    sensing = cmd == S6SY761_SENSE_ON;
    return 0;
}
static int i2c_smbus_write_byte_data(struct i2c_client *c, int reg, int value) {
    (void)c; assert(reg == S6SY761_APPLICATION_MODE); power = value; return 0;
}
static int i2c_smbus_write_word_data(struct i2c_client *c, int reg, int value) {
    (void)c; (void)value; assert(reg == S6SY761_WAKEUP_GESTURE_MODE); return 0;
}
static int i2c_smbus_read_byte_data(struct i2c_client *c, int reg) {
    (void)c; assert(reg == S6SY761_APPLICATION_MODE); return power;
}
static void disable_irq(int irq) { (void)irq; assert(!irq_disabled); irq_disabled++; }
static void enable_irq(int irq) { (void)irq; assert(irq_disabled); irq_disabled--; }
static void dev_err(struct device *dev, const char *s) { (void)dev; (void)s; }
static void usleep_range(int min, int max) { (void)min; (void)max; }
static void input_mt_slot(struct input_dev *d, int slot) { (void)d; (void)slot; }
static void input_mt_report_slot_state(struct input_dev *d, int tool, bool active) {
    (void)d; (void)tool; assert(!active);
}
static void input_mt_sync_frame(struct input_dev *d) { (void)d; }
static void input_sync(struct input_dev *d) { (void)d; }
static int kstrtou8(const char *s, int base, u8 *v) { *v = strtoul(s, NULL, base); return 0; }
'''
for name in ("s6sy761_input_open", "s6sy761_input_close", "s6sy761_runtime_suspend",
             "s6sy761_runtime_resume", "s6sy761_set_gesture_mode", "gesture_mode_store"):
    code += "\n" + driver_tests.function(source, name) + "\n"
code += r'''
static void reset(void) {
    state = (struct s6sy761_data){ .client = &client, .input = &touch,
        .gesture_input = &gesture, .tx_channel = 10 };
    refs = locks = irq_disabled = sensing = sense_writes = fail_sense = pm_error = 0;
    power = S6SY761_APP_SLEEP;
}
static void mode(unsigned int n) {
    char value[2] = { '0' + n, 0 };
    assert(gesture_mode_store(&client.dev, NULL, value, 1) == 1);
    assert(!locks && !irq_disabled);
}
int main(void) {
    reset();
    assert(s6sy761_input_open(&touch) == 0);
    mode(1); mode(0);
    /* Regression: releasing the mode transaction must not suspend active touch. */
    assert(power == S6SY761_APP_NORMAL && sensing && refs == 1);
    s6sy761_input_close(&touch);
    assert(!refs && !sensing && power == S6SY761_APP_SLEEP);
    for (int order = 0; order < 2; order++) {
        struct input_dev *first = order ? &gesture : &touch;
        struct input_dev *last = order ? &touch : &gesture;
        reset();
        assert(s6sy761_input_open(first) == 0);
        assert(s6sy761_input_open(last) == 0);
        assert(refs == 2 && sensing && sense_writes == 1);
        for (int i = 0; i < 20; i++) { mode(1); mode(2); mode(0); }
        assert(refs == 2 && power == S6SY761_APP_NORMAL);
        s6sy761_input_close(first);
        assert(refs == 1 && sensing && sense_writes == 1);
        mode(2);
        s6sy761_input_close(last);
        assert(!refs && !sensing && state.sensing_users == 0);
        assert(s6sy761_input_open(&touch) == 0);
        mode(0);
        assert(sensing && power == S6SY761_APP_NORMAL && refs == 1);
        s6sy761_input_close(&touch);
    }
    reset(); fail_sense = 1;
    assert(s6sy761_input_open(&touch) == -EIO);
    assert(!refs && !state.sensing_users);
    reset(); pm_error = -EHOSTDOWN;
    assert(s6sy761_input_open(&gesture) == -EHOSTDOWN);
    assert(!refs && !state.sensing_users && !sense_writes);
    puts("PASS: runtime PM ownership, both input close orders, 120 mode transitions, reopen and failure cleanup");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    path = Path(tmp)
    (path / "test.c").write_text(code)
    subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
                    "-Wno-unused-parameter", str(path / "test.c"), "-o", str(path / "test")], check=True)
    subprocess.run([str(path / "test")], check=True)

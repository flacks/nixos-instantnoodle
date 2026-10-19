#!/usr/bin/env python3
"""Execute the patched driver's packet decoder and mode transaction with fake I2C."""

import argparse
from pathlib import Path
import subprocess
import tempfile


def function(source, name):
    start = source.index("static ", source.rfind("\nstatic ", 0, source.index(name)) + 1)
    brace = source.index("{", source.index(name, start))
    depth = 1
    end = brace + 1
    while depth:
        depth += (source[end] == "{") - (source[end] == "}")
        end += 1
    return source[start:end]


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("source", type=Path)
    args = parser.parse_args()
    source = args.source.read_text()
    code = r'''
#include <assert.h>
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
typedef uint8_t u8;
#define READ_ONCE(x) (x)
#define WRITE_ONCE(x, y) ((x) = (y))
#define S6SY761_EVENT_SIZE 8
#define S6SY761_MASK_EID 3
#define S6SY761_EVENT_ID_COORDINATE 0
#define S6SY761_EVENT_ID_STATUS 1
#define S6SY761_EVENT_ID_GESTURE 2
#define S6SY761_GESTURE_DOUBLE_TAP 0
#define S6SY761_GESTURE_SINGLE_TAP 14
#define S6SY761_WAKEUP_GESTURE_MODE 0x39
#define S6SY761_APPLICATION_MODE 0xe4
#define S6SY761_APP_LOW_POWER 1
#define S6SY761_APP_NORMAL 0
#define EV_MSC 4
#define MSC_GESTURE 2
#define MT_TOOL_FINGER 0
struct input_dev { int unused; };
struct device { int unused; };
struct device_attribute { int unused; };
struct i2c_client { int irq; };
struct s6sy761_data {
    struct i2c_client *client;
    struct input_dev *input, *gesture_input;
    int mode_lock;
    u8 gesture_mode, tx_channel, data[32 * 8];
};
static struct i2c_client client;
static struct input_dev touch, gesture;
static struct s6sy761_data state;
static int events, coordinates, syncs, last_gesture, releases, writes;
static int fail_at, pm_error, pm_refs, locks, irq_disabled, restore_errors;
static int read_override = -1, power;
static int read_mismatches, reads, delays;
static void *dev_get_drvdata(struct device *d) { (void)d; return &state; }
static int kstrtou8(const char *s, int base, u8 *v) {
    char *end; long n = strtol(s, &end, base);
    if (*end != '\0' && *end != '\n') return -EINVAL;
    if (n < 0 || n > 255) return -ERANGE;
    *v = n; return 0;
}
static int pm_runtime_resume_and_get(struct device *d) {
    (void)d; if (pm_error) return pm_error; pm_refs++; return 0;
}
static void pm_runtime_put(struct device *d) { (void)d; assert(pm_refs == 1); pm_refs--; }
static void mutex_lock(int *m) { (void)m; assert(!locks); locks++; }
static void mutex_unlock(int *m) { (void)m; assert(locks == 1); locks--; }
static void disable_irq(int irq) { (void)irq; assert(!irq_disabled); irq_disabled++; }
static void enable_irq(int irq) { (void)irq; assert(irq_disabled); irq_disabled--; }
static void dev_err(struct device *d, const char *s) { (void)d; (void)s; restore_errors++; }
static void usleep_range(int min, int max) {
    assert(min == 10000 && max == 12000); delays++;
}
static int i2c_smbus_write_word_data(struct i2c_client *c, int reg, int value) {
    (void)c; assert(reg == 0x39); assert(value == 0 || value == 0xffff);
    assert(irq_disabled && locks && pm_refs); return ++writes == fail_at ? -EIO : 0;
}
static int i2c_smbus_write_byte_data(struct i2c_client *c, int reg, int value) {
    (void)c; assert(reg == 0xe4); assert(irq_disabled && locks && pm_refs);
    if (++writes == fail_at) return -EIO; power = value; return 0;
}
static int i2c_smbus_read_byte_data(struct i2c_client *c, int reg) {
    (void)c; assert(reg == 0xe4); reads++;
    if (read_mismatches) { read_mismatches--; return 2; }
    return read_override == -1 ? power : read_override;
}
static void input_mt_slot(struct input_dev *d, int slot) { assert(d == &touch); (void)slot; }
static void input_mt_report_slot_state(struct input_dev *d, int tool, bool active) {
    assert(d == &touch && tool == MT_TOOL_FINGER && !active); releases++;
}
static void input_mt_sync_frame(struct input_dev *d) { assert(d == &touch); }
static void input_sync(struct input_dev *d) { assert(d == &touch || d == &gesture); syncs++; }
static void input_event(struct input_dev *d, int type, int code, int value) {
    assert(d == &gesture && type == EV_MSC && code == MSC_GESTURE);
    events++; last_gesture = value;
}
static void s6sy761_handle_coordinates(struct s6sy761_data *d, u8 *event) {
    (void)d; (void)event; coordinates++;
}
'''
    for name in ("s6sy761_handle_events", "s6sy761_set_gesture_mode", "gesture_mode_store"):
        code += "\n" + function(source, name) + "\n"
    code += r'''
static void reset(void) {
    state = (struct s6sy761_data){ .client = &client, .input = &touch,
        .gesture_input = &gesture, .tx_channel = 10 };
    events = coordinates = syncs = releases = writes = last_gesture = 0;
    pm_refs = locks = irq_disabled = restore_errors = fail_at = pm_error = power = 0;
    read_override = -1;
    read_mismatches = reads = delays = 0;
}
static void clean(void) { assert(!pm_refs && !locks && !irq_disabled); }
int main(void) {
    for (int mode = 0; mode <= 2; mode++) {
        for (int id = 0; id <= 255; id++) {
            reset(); state.gesture_mode = mode;
            state.data[0] = 2; state.data[1] = id;
            s6sy761_handle_events(&state, 1);
            bool expected = (mode == 1 && id == 14) || (mode == 2 && id == 0);
            assert(events == expected && coordinates == 0 && syncs == expected);
            if (expected) assert(last_gesture == mode);
        }
        reset(); state.gesture_mode = mode; state.data[0] = 4;
        s6sy761_handle_events(&state, 1);
        assert(coordinates == (mode == 0) && !events);
    }
    struct device dev; struct device_attribute attr;
    const char *invalid[] = {"3", "255", "256", "-1", "garbage"};
    for (unsigned i = 0; i < sizeof(invalid)/sizeof(*invalid); i++) {
        reset(); assert(gesture_mode_store(&dev, &attr, invalid[i], 1) < 0);
        assert(writes == 0); clean();
    }
    for (int old = 0; old < 3; old++) {
        for (int mode = 0; mode < 3; mode++) {
            char value[2] = {'0' + mode, 0};
            reset(); state.gesture_mode = old;
            assert(gesture_mode_store(&dev, &attr, value, 1) == 1);
            assert(state.gesture_mode == mode && power == (mode != 0));
            assert(releases == 10); clean();
            for (int fail = 1; fail <= 2; fail++) {
                reset(); state.gesture_mode = old; fail_at = fail;
                assert(gesture_mode_store(&dev, &attr, value, 1) == -EIO);
                assert(state.gesture_mode == old && power == (old != 0));
                assert(!releases && !restore_errors); clean();
            }
        }
    }
    reset(); pm_error = -EHOSTDOWN;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EHOSTDOWN);
    assert(!writes); clean();
    reset(); read_override = 3;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EIO);
    assert(state.gesture_mode == 0 && restore_errors == 1); clean();
    /* After resume the firmware accepts writes while reporting mode 2.
     * Retry only mismatched acknowledgments, using the stock limit. */
    const int busy_reads[] = {1, 4, 12, 19};
    for (int mode = 0; mode < 3; mode++) {
        for (unsigned i = 0; i < sizeof(busy_reads)/sizeof(*busy_reads); i++) {
            char value[2] = {'0' + mode, 0};
            reset(); state.gesture_mode = (mode + 1) % 3;
            read_mismatches = busy_reads[i];
            assert(gesture_mode_store(&dev, &attr, value, 1) == 1);
            assert(state.gesture_mode == mode && power == (mode != 0));
            assert(reads == busy_reads[i] + 1 && delays == reads);
            assert(writes == 2 * reads && releases == 10 && !restore_errors);
            clean();
        }
    }
    /* Twenty mismatches must fail the request, not publish an unconfirmed mode.
     * Restoring the old mode is a separate bounded transaction. */
    reset(); read_mismatches = 20;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EIO);
    assert(state.gesture_mode == 0 && power == 0 && reads == 21);
    assert(!releases && !restore_errors); clean();
    reset(); read_override = 2;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EIO);
    assert(state.gesture_mode == 0 && reads == 40 && delays == 40);
    assert(writes == 80 && !releases && restore_errors == 1); clean();
    /* A real I2C error is not a firmware-busy acknowledgment. */
    reset(); read_override = -EREMOTEIO;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EREMOTEIO);
    assert(state.gesture_mode == 0 && reads == 2 && !releases);
    assert(restore_errors == 1); clean();
    reset(); read_mismatches = 2; fail_at = 5;
    assert(gesture_mode_store(&dev, &attr, "1", 1) == -EIO);
    assert(state.gesture_mode == 0 && power == 0 && reads == 3);
    assert(writes == 7 && !releases && !restore_errors); clean();
    puts("PASS: 768 gesture packets; coordinate isolation; mode changes and I2C/PM failures");
    puts("PASS: delayed mode acknowledgment, final-attempt success, bounded failure and transport errors");
}
'''
    with tempfile.TemporaryDirectory() as tmp:
        path = Path(tmp)
        (path / "test.c").write_text(code)
        subprocess.run(["cc", "-std=c11", "-Wall", "-Wextra", "-Werror", "-Wno-misleading-indentation",
                        "-Wno-unused-parameter", str(path / "test.c"), "-o", str(path / "test")], check=True)
        subprocess.run([str(path / "test")], check=True)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Exercise system-sleep power, retained sensing clients and IRQ ordering."""

import importlib.util
from pathlib import Path
import subprocess
import sys
import tempfile


sys.dont_write_bytecode = True
source_path = Path(sys.argv[1])
helper_path = Path(sys.argv[2]) if len(sys.argv) > 2 else Path(__file__).with_name("test-driver.py")
spec = importlib.util.spec_from_file_location("driver_tests", helper_path)
driver_tests = importlib.util.module_from_spec(spec)
spec.loader.exec_module(driver_tests)
source = source_path.read_text()

code = r'''
#include <assert.h>
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
typedef uint8_t u8;
#define WRITE_ONCE(x, y) ((x) = (y))
#define S6SY761_SENSE_ON 0x10
struct device { int unused; };
struct i2c_client { struct device dev; int irq; };
struct s6sy761_data {
	struct i2c_client *client;
	u8 gesture_mode;
	unsigned int sensing_users;
	int mode_lock;
};
static struct i2c_client client = { .irq = 39 };
static struct s6sy761_data state = { .client = &client };
static void mutex_lock(int *lock) { assert(!*lock); *lock = 1; }
static void mutex_unlock(int *lock) { assert(*lock); *lock = 0; }
static int irq_disabled;
static int power_error;
static int sensing_error;
static int sensing;
static int sensing_commands;
static int sequence;
static void *dev_get_drvdata(struct device *dev)
{
	return &state;
}
static void disable_irq(int irq)
{
	assert(irq == 39);
	assert(!irq_disabled);
	irq_disabled = 1;
}
static void enable_irq(int irq)
{
	assert(irq == 39);
	assert(!state.mode_lock && irq_disabled);
	irq_disabled = 0;
	sequence = sequence * 10 + 4;
}
static void s6sy761_power_off(struct s6sy761_data *sdata)
{
	assert(sdata == &state);
	disable_irq(sdata->client->irq);
	sensing = 0;
}
static int s6sy761_power_on(struct s6sy761_data *sdata)
{
	assert(sdata == &state);
	assert(irq_disabled);
	sequence = sequence * 10 + 2;
	return power_error;
}
static int __attribute__((unused))
i2c_smbus_write_byte(struct i2c_client *target, u8 command)
{
	assert(target == &client);
	assert(command == S6SY761_SENSE_ON);
	assert(irq_disabled);
	assert(state.sensing_users && state.mode_lock);
	sensing_commands++;
	sequence = sequence * 10 + 3;
	if (sensing_error)
		return sensing_error;
	sensing = 1;
	return 0;
}
'''

for name in ("s6sy761_suspend", "s6sy761_resume"):
	code += "\n" + driver_tests.function(source, name) + "\n"

code += r'''
static void reset(void)
{
	state.gesture_mode = 2;
	state.sensing_users = 2;
	irq_disabled = 0;
	power_error = 0;
	sensing_error = 0;
	sensing = 1;
	sensing_commands = 0;
	sequence = 0;
}
int main(void)
{
	for (unsigned int users = 0; users <= 2; users++) {
		reset();
		state.sensing_users = users;
		for (int cycle = 0; cycle < 3; cycle++) {
			sequence = 0;
			assert(s6sy761_suspend(&client.dev) == 0);
			assert(irq_disabled && !sensing);
			assert(s6sy761_resume(&client.dev) == 0);
			assert(state.gesture_mode == 0);
			assert(state.sensing_users == users);
			assert(sensing == (users != 0));
			assert(sequence == (users ? 234 : 24));
			assert(sensing_commands == (users ? cycle + 1 : 0));
			assert(!irq_disabled);
		}
	}

	reset();
	assert(s6sy761_suspend(&client.dev) == 0);
	power_error = -ENODEV;
	assert(s6sy761_resume(&client.dev) == -ENODEV);
	assert(sequence == 2);
	assert(irq_disabled);
	assert(!sensing_commands);
	assert(state.sensing_users == 2);

	reset();
	assert(s6sy761_suspend(&client.dev) == 0);
	sensing_error = -EREMOTEIO;
	assert(s6sy761_resume(&client.dev) == -EREMOTEIO);
	assert(sequence == 23 && sensing_commands == 1);
	assert(irq_disabled && !sensing);
	assert(state.sensing_users == 2);

	puts("PASS: retained input sensing restored before IRQ enable; idle and repeated resume; power/sensing failures");
}
'''

with tempfile.TemporaryDirectory() as tmp:
	path = Path(tmp)
	(path / "test.c").write_text(code)
	subprocess.run(
		[
			"cc", "-std=c11", "-Wall", "-Wextra", "-Werror",
			"-Wno-unused-parameter", str(path / "test.c"),
			"-o", str(path / "test"),
		],
		check=True,
	)
	subprocess.run([str(path / "test")], check=True)

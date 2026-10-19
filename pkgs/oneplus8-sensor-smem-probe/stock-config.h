/* SPDX-License-Identifier: GPL-2.0-only */
/* IN2017 DTBO entry 16, with the two-source ABI of its own stock SLPI. */
#define SENSOR_SIZE 4768
#define VECTOR_WORD(type) (1 + (type) * 93)
#define HARDWARE_WORD(type) (VECTOR_WORD(type) + 1)
#define HARDWARE_CHOICE_WORD(type, choice) (HARDWARE_WORD(type) + (choice) * 46)
#define CHOICE_PARAMETER_WORD(type, choice, index) (HARDWARE_CHOICE_WORD(type, choice) + 11 + (index))
#define REGISTER_WORD(type, index) (HARDWARE_WORD(type) + 1 + (index))
#define PARAMETER_WORD(type, index) (HARDWARE_WORD(type) + 11 + (index))
#define FEATURE_WORD(type, index) (HARDWARE_WORD(type) + 36 + (index))

/* Host-order words; writel() supplies the firmware's little-endian encoding. */
static const unsigned int stock_sensor_table[SENSOR_SIZE / 4] = {
	/* BMI260: registry bus/IRQ, direction 1. */
	[HARDWARE_WORD(0)] = 0xff01ff08,
	/* Magnetometer alternatives from this project's DTBO, direction 4.
	 * AKM0991x and MMC5603 choices; bus and IRQ use the registry.
	 * Soft-iron parameters are copied by the stock parser without scaling.
	 */
	[VECTOR_WORD(2)] = 2,
	[HARDWARE_CHOICE_WORD(2, 0)] = 0xff04ff01,
	[CHOICE_PARAMETER_WORD(2, 0, 0)] = 10000,
	[CHOICE_PARAMETER_WORD(2, 0, 8)] = 10000,
	[CHOICE_PARAMETER_WORD(2, 0, 16)] = 10000,
	[HARDWARE_CHOICE_WORD(2, 1)] = 0xff04ff02,
	[CHOICE_PARAMETER_WORD(2, 1, 0)] = 9989,
	[CHOICE_PARAMETER_WORD(2, 1, 2)] = 435,
	[CHOICE_PARAMETER_WORD(2, 1, 4)] = 54,
	[CHOICE_PARAMETER_WORD(2, 1, 6)] = 160,
	[CHOICE_PARAMETER_WORD(2, 1, 8)] = 10079,
	[CHOICE_PARAMETER_WORD(2, 1, 10)] = 65,
	[CHOICE_PARAMETER_WORD(2, 1, 11)] = 1,
	[CHOICE_PARAMETER_WORD(2, 1, 12)] = 125,
	[CHOICE_PARAMETER_WORD(2, 1, 14)] = 93,
	[CHOICE_PARAMETER_WORD(2, 1, 15)] = 1,
	[CHOICE_PARAMETER_WORD(2, 1, 16)] = 10284,
	/* STK33502 light: bus 5, registry direction, IRQ 136. */
	[VECTOR_WORD(3)] = 3,
	[HARDWARE_WORD(3)] = 0x88ff0501,
	[PARAMETER_WORD(3, 6)] = 1001, /* Parser default: gold-reset-scale. */
	[FEATURE_WORD(3, 0)] = 2, /* als-type */
	[FEATURE_WORD(3, 1)] = 1, /* is-unit-device */
	[FEATURE_WORD(3, 3)] = 466, /* als-factor */
	[FEATURE_WORD(3, 5)] = 10, /* als_buffer_length */
	[FEATURE_WORD(3, 6)] = 1057, /* Parser default: normalization_value. */
	/* STK33502 proximity: same bus and IRQ. */
	[VECTOR_WORD(4)] = 4,
	[HARDWARE_WORD(4)] = 0x88ff0501,
	[REGISTER_WORD(4, 0)] = 4, /* DT parameter-number, not array length. */
	[REGISTER_WORD(4, 1)] = 0x01,
	[REGISTER_WORD(4, 2)] = 0x23,
	[REGISTER_WORD(4, 3)] = 0x03,
	[REGISTER_WORD(4, 4)] = 0x80,
	[FEATURE_WORD(4, 0)] = 1, /* ps-type */
	[FEATURE_WORD(4, 1)] = 2600, /* ps_saturation */
};

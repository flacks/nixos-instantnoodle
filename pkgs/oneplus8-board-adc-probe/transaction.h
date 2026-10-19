/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ONEPLUS8_BOARD_ADC_TRANSACTION_H
#define ONEPLUS8_BOARD_ADC_TRANSACTION_H

/* The caller holds the existing ADC driver's mutex throughout this transaction. */
struct board_adc_io {
	void *context;
	int (*read)(void *context, unsigned int offset, unsigned char *buf,
		    unsigned int count);
	int (*write)(void *context, unsigned int offset, const unsigned char *buf,
		     unsigned int count);
	int (*wait)(void *context);
};

struct board_adc_result {
	unsigned int raw;
	unsigned int microvolts;
	unsigned int millivolts;
	int restore_error;
};

static int board_adc_sample(const struct board_adc_io *io, unsigned char mux,
			    struct board_adc_result *result)
{
	unsigned char saved[5], restored[5], data[2], status, disabled = 0;
	unsigned char request[] = { 0x28, 0x80, mux, 0x00, 0x80, 0x80 };
	unsigned int i;
	int ret, cleanup;

	*result = (struct board_adc_result) { 0 };
	ret = io->read(io->context, 0x08, &status, 1);
	if (ret)
		return ret;
	if (status & 0x02)
		return -EBUSY;
	ret = io->read(io->context, 0x42, saved, sizeof(saved));
	if (ret)
		return ret;

	/* Any failed write can have partially changed the peripheral. */
	ret = io->write(io->context, 0x42, request, sizeof(request));
	if (!ret)
		ret = io->wait(io->context);
	if (!ret)
		ret = io->read(io->context, 0x50, data, sizeof(data));
	if (!ret) {
		result->raw = data[0] | (data[1] << 8);
		if (result->raw == 0x8000) {
			ret = -EINVAL;
		} else {
			/* Match the OEM voltage helper's signed-code handling. */
			if (result->raw & 0x8000)
				result->raw = 0;
			result->microvolts = result->raw * 1875000ULL / 28900;
			result->millivolts = (result->microvolts + 500) / 1000;
		}
	}

	/* Stop conversion before restoring settings. Never replay CONV_REQ. */
	cleanup = io->write(io->context, 0x46, &disabled, 1);
	if (cleanup) {
		result->restore_error = cleanup;
		return cleanup;
	}
	cleanup = io->write(io->context, 0x42, saved, 4);
	if (!cleanup)
		cleanup = io->write(io->context, 0x46, saved + 4, 1);
	if (!cleanup)
		cleanup = io->read(io->context, 0x42, restored, sizeof(restored));
	if (!cleanup) {
		for (i = 0; i < sizeof(saved); i++) {
			if (saved[i] != restored[i]) {
				cleanup = -EIO;
				break;
			}
		}
	}
	result->restore_error = cleanup;
	return cleanup ? cleanup : ret;
}

#endif

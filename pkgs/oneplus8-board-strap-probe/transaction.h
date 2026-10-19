/* SPDX-License-Identifier: GPL-2.0 */
#ifndef ONEPLUS8_BOARD_STRAP_TRANSACTION_H
#define ONEPLUS8_BOARD_STRAP_TRANSACTION_H

/* Caller owns the GPIO and holds its controller and pin mux locks. */
struct board_strap_io {
	void *context;
	int (*read)(void *context, unsigned int offset, unsigned char *value);
	int (*write)(void *context, unsigned int offset, unsigned char value);
	void (*wait)(void *context);
};

struct board_strap_result {
	unsigned char status;
	int restore_error;
};

static int board_strap_sample(const struct board_strap_io *io,
			      struct board_strap_result *result)
{
	unsigned char saved_vin, saved_pull, restored;
	int ret, cleanup;

	*result = (struct board_strap_result) { 0 };
	ret = io->read(io->context, 0x41, &saved_vin);
	if (ret)
		return ret;
	ret = io->read(io->context, 0x42, &saved_pull);
	if (ret)
		return ret;
	/* Only the already-qualified input configuration may be sampled. */
	if (saved_vin != 0 || saved_pull != 5)
		return -EBUSY;

	ret = io->write(io->context, 0x41, 0);
	if (!ret)
		ret = io->write(io->context, 0x42, 0);
	if (!ret) {
		io->wait(io->context);
		ret = io->read(io->context, 0x08, &result->status);
	}

	/* Restore both registers even if a write reported partial failure. */
	cleanup = io->write(io->context, 0x42, saved_pull);
	result->restore_error = cleanup;
	cleanup = io->write(io->context, 0x41, saved_vin);
	if (cleanup && !result->restore_error)
		result->restore_error = cleanup;
	cleanup = io->read(io->context, 0x42, &restored);
	if (!cleanup && restored != saved_pull)
		cleanup = -EIO;
	if (cleanup && !result->restore_error)
		result->restore_error = cleanup;
	cleanup = io->read(io->context, 0x41, &restored);
	if (!cleanup && restored != saved_vin)
		cleanup = -EIO;
	if (cleanup && !result->restore_error)
		result->restore_error = cleanup;
	return result->restore_error ? result->restore_error : ret;
}

#endif

// SPDX-License-Identifier: GPL-2.0-only
/* Manual G5 lifecycle, sensor and algorithm diagnostic. No image export. */
#define NAME "oneplus8-fingerprint-app-probe"
#include "board.h"
#include <linux/firmware.h>
#include <linux/mm.h>
#include <linux/timekeeping.h>
#include <linux/unaligned.h>
#include <linux/firmware/qcom/qcom_scm.h>
#include <linux/firmware/qcom/qcom_tzmem.h>
#include <linux/firmware/qcom/qcom_qseecom_lifecycle.h>
#include <crypto/sha2.h>

#define G5_FIRMWARE "oneplus8-fingerprint/gfp9608.packed"
#define G5_MDT_SIZE 7464
#define G5_IMAGE_SIZE 7024944
/* The installed TZ start handler checks the sum of both wire lengths. */
#define G5_STAGING_SIZE (G5_MDT_SIZE + G5_IMAGE_SIZE)

static const u8 image_digest[SHA256_DIGEST_SIZE] = {
	0xe0, 0xa5, 0xff, 0x51, 0x46, 0x62, 0x11, 0x9d,
	0xf8, 0xa7, 0xd6, 0xe6, 0xe2, 0x7c, 0x85, 0x1e,
	0xdf, 0x3c, 0x7d, 0x2f, 0xcd, 0xef, 0x7a, 0xab,
	0xa5, 0x3c, 0xf3, 0x78, 0x0e, 0x0f, 0x5f, 0xe7,
};
static bool run;
module_param(run, bool, 0400);
MODULE_PARM_DESC(run, "Explicitly perform one G5 app load followed by shutdown");
static bool detect;
module_param(detect, bool, 0400);
MODULE_PARM_DESC(detect, "Also send the stock sensor wake, preparation and detection packets once");
static bool initialize;
module_param(initialize, bool, 0400);
MODULE_PARM_DESC(initialize, "After detection, try the stock Delmar initialization once; requires detect=1");
static bool initialized;
module_param(initialized, bool, 0444);
static bool algorithm;
module_param(algorithm, bool, 0400);
MODULE_PARM_DESC(algorithm, "Initialize the stock algorithm once; requires initialize=1; no enrollment");
static bool algorithm_initialized;
module_param(algorithm_initialized, bool, 0444);
static unsigned int algorithm_flags, algorithm_width, algorithm_height;
module_param(algorithm_flags, uint, 0444);
module_param(algorithm_width, uint, 0444);
module_param(algorithm_height, uint, 0444);
static bool capture;
module_param(capture, bool, 0400);
MODULE_PARM_DESC(capture, "Read one frame inside the stock app; requires initialize=1; exports no image");
static bool frame_read;
module_param(frame_read, bool, 0444);
static bool detected;
module_param(detected, bool, 0444);
static unsigned int sensor_type, sensor_class, sensor_width, sensor_height;
module_param(sensor_type, uint, 0444);
module_param(sensor_class, uint, 0444);
module_param(sensor_width, uint, 0444);
module_param(sensor_height, uint, 0444);
static int result = -EINPROGRESS;
module_param(result, int, 0444);
static bool retained;
module_param(retained, bool, 0444);
static unsigned int app_id;
module_param(app_id, uint, 0400);

static struct qcom_tzmem_pool *pool;
static void *image;
static u8 *command_memory;

static int prepare_image(void)
{
	const struct firmware *firmware;
	const struct qcom_tzmem_pool_config config = {
		.initial_size = PAGE_ALIGN(G5_STAGING_SIZE) + (detect ? 2 * PAGE_SIZE : 0),
		.policy = QCOM_TZMEM_POLICY_STATIC,
	};
	u8 digest[SHA256_DIGEST_SIZE];
	int ret;

	ret = request_firmware_direct(&firmware, G5_FIRMWARE, &pdev->dev);
	if (ret)
		return ret;
	ret = -EBADMSG;
	if (firmware->size != G5_IMAGE_SIZE)
		goto out;
	sha256(firmware->data, firmware->size, digest);
	if (memcmp(digest, image_digest, sizeof(digest)))
		goto out;
	pool = qcom_tzmem_pool_new(&config);
	if (IS_ERR(pool)) {
		ret = PTR_ERR(pool);
		pool = NULL;
		goto out;
	}
	image = qcom_tzmem_alloc(pool, G5_STAGING_SIZE, GFP_KERNEL);
	if (!image) {
		ret = -ENOMEM;
		goto out;
	}
	memset(image, 0, G5_STAGING_SIZE);
	memcpy(image, firmware->data, G5_IMAGE_SIZE);
	if (detect) {
		command_memory = qcom_tzmem_alloc(pool, 2 * PAGE_SIZE, GFP_KERNEL);
		if (!command_memory) {
			ret = -ENOMEM;
			goto out;
		}
		memset(command_memory, 0, 2 * PAGE_SIZE);
	}
	ret = 0;
out:
	release_firmware(firmware);
	return ret;
}

static void release_image(void)
{
	if (command_memory) {
		memzero_explicit(command_memory, 2 * PAGE_SIZE);
		qcom_tzmem_free(command_memory);
		command_memory = NULL;
	}
	if (image) {
		memzero_explicit(image, G5_STAGING_SIZE);
		qcom_tzmem_free(image);
		image = NULL;
	}
	if (pool) {
		qcom_tzmem_pool_free(pool);
		pool = NULL;
	}
}

static void report(const char *operation, int ret,
		   const struct qcom_scm_qseecom_outcome *out)
{
	pr_info(NAME ": %s ret=%d completion=%u transport=%d listener=%d result=%llx type=%llx data=%llx app_id=%u\n",
		operation, ret, out->completion, out->transport_status, out->listener_status,
		out->result, out->response_type, out->data, out->app_id);
}

static int record_detection(const u8 *payload)
{
	sensor_type = get_unaligned_le32(payload + 28);
	sensor_class = get_unaligned_le32(payload + 32);
	sensor_width = get_unaligned_le32(payload + 36);
	sensor_height = get_unaligned_le32(payload + 40);
	pr_info(NAME ": type=%u class=%u dimensions=%ux%u\n",
		sensor_type, sensor_class, sensor_width, sensor_height);
	/* These are the two classes and dimensions in this exact signed app. */
	if (sensor_type != 3 || sensor_class > 1 ||
	    sensor_width != 182 || sensor_height != 132)
		return -EPROTO;
	detected = true;
	return 0;
}

/* Installed G5 HAL: 64-byte aliased envelope, no log or DSP allocation.
 * HalContext::init calls Sensor::doWakeup before SensorDetector::init/detect.
 * Module 1002 commands 9/0/1, optional 2, optional algorithm 1001/0,
 * and optional sensor 1002 commands 3/101. No template commands.
 * The TA returns a sensor class, not the raw hardware chip/revision words.
 */
static int detect_sensor(struct qcom_scm_qseecom_outcome *out)
{
	static const struct {
		u32 module, id, length;
		const char *name;
		const bool *enabled;
	} commands[] = {
		{ 1002, 9, 32, "wake", NULL },
		{ 1002, 0, 28, "prepare", NULL },
		{ 1002, 1, 44, "detect", NULL },
		{ 1002, 2, 272, "initialize", &initialize },
		{ 1001, 0, 40, "algorithm-initialize", &algorithm },
		{ 1002, 3, 56, "capture-prepare", &capture },
		{ 1002, 101, 80, "frame-read", &capture },
	};
	/* Match stock DMA-buffer page separation and full whitelisted extent.
	 * The TZ allocator aligns its allocations and size to PAGE_SIZE.
	 */
	u8 *outer = command_memory, *payload = command_memory + PAGE_SIZE;
	const struct qcom_scm_qseecom_ref32 ref = {
		.buffer = payload, .size = PAGE_SIZE, .offset = 0,
	};
	u32 module, command, outer_status, sensor_status;
	unsigned int step, sequence = 0;
	int ret;

	for (step = 0; step < ARRAY_SIZE(commands); step++) {
		if (commands[step].enabled && !*commands[step].enabled)
			continue;
		module = commands[step].module;
		command = commands[step].id;
		memset(command_memory, 0, 2 * PAGE_SIZE);
		put_unaligned_le32(commands[step].length, outer + 8);
		put_unaligned_le32(++sequence, outer + 12);
		put_unaligned_le64(ktime_get_real_ns() / 1000000, outer + 16);
		put_unaligned_le32(U32_MAX, outer + 28);
		put_unaligned_le32(module, payload + 4);
		put_unaligned_le32(command, payload + 8);
		put_unaligned_le32(U32_MAX, payload + 12);
		if (module == 1002 && command == 2) {
			/* Only the physically verified direct-chip class is in scope.
			 * Match stock HAL's field, not a guessed generic init packet.
			 * This skips store put/commit, but reads may repair backups;
			 * no filesystem listener is provided by this diagnostic.
			 */
			if (sensor_class != 0)
				return -EOPNOTSUPP;
			put_unaligned_le32(1, payload + 268);
		} else if (module == 1002 && command == 3) {
			/* Stock enrollment captureImage(1, 0) forces the first flag
			 * to 1. The single detected sensor is ID 1. Offset 40 is
			 * a packed sensor selection, not an external image address.
			 */
			put_unaligned_le32(1, payload + 28);
			put_unaligned_le32(1, payload + 32);
			put_unaligned_le64(1, payload + 40);
		} else if (module == 1002 && command == 101) {
			/* Exact 1080-wide OnePlus 8 HAL defaults: sensor ID 1,
			 * sensor/touch center (540, 1910), float radius 84, field
			 * 127. Area flags and remaining fields start at zero.
			 * The trusted app owns all image buffers; none is exported.
			 */
			put_unaligned_le64(1, payload + 32);
			put_unaligned_le32(540, payload + 44);
			put_unaligned_le32(1910, payload + 48);
			put_unaligned_le32(540, payload + 52);
			put_unaligned_le32(1910, payload + 56);
			put_unaligned_le32(0x42a80000, payload + 60);
			put_unaligned_le32(127, payload + 64);
		}
		ret = qcom_scm_qseecom_app_send_mod32_checked(app_id,
			outer, 64, outer, 64, command_memory + 64, &ref, 1, out);
		report(commands[step].name, ret, out);
		if (ret)
			return ret;
		if (out->completion != QCOM_QSEECOM_COMPLETED)
			return -EPROTO;
		outer_status = get_unaligned_le32(outer + 28);
		sensor_status = get_unaligned_le32(payload + 12);
		pr_info(NAME ": module=%u command=%u outer_status=%x sensor_status=%x\n",
			module, command, outer_status, sensor_status);
		/* An outer rejection can precede nested dispatch entirely. */
		if (outer_status == U32_MAX)
			return -EPROTO;
		if (outer_status)
			return -EREMOTEIO;
		if (sensor_status == U32_MAX ||
		    get_unaligned_le32(payload + 4) != module ||
		    get_unaligned_le32(payload + 8) != command)
			return -EPROTO;
		if (sensor_status)
			return -EREMOTEIO;
		if (module == 1001) {
			/* DelmarAlgo::init sends 40 zero-initialized bytes. The app
			 * allocates private processing state and may load calibration
			 * or use its built-in defaults. This does not prove quality.
			 * Custom command 20 is excluded: it can copy stored objects.
			 */
			algorithm_flags = get_unaligned_le32(payload + 28);
			algorithm_width = get_unaligned_le32(payload + 32);
			algorithm_height = get_unaligned_le32(payload + 36);
			pr_info(NAME ": algorithm flags=%x dimensions=%ux%u\n",
				algorithm_flags, algorithm_width, algorithm_height);
			if ((algorithm_flags & ~1U) || algorithm_width != 120 ||
			    algorithm_height != 180)
				return -EPROTO;
			algorithm_initialized = true;
		} else if (module == 1002 && command == 1) {
			ret = record_detection(payload);
			if (ret)
				return ret;
		} else if (module == 1002 && command == 2) {
			/* Report metadata only; never expose calibration or sensor IDs.
			 * Shared pages are wiped after understood owned shutdown.
			 */
			if (get_unaligned_le32(payload + 184) != 2 ||
			    get_unaligned_le32(payload + 192) != 1 ||
			    get_unaligned_le32(payload + 264) != 64 ||
			    get_unaligned_le32(payload + 268) != 1 ||
			    payload[28 + 0x77] != 0)
				return -EPROTO;
			initialized = true;
			pr_info(NAME ": initialization metadata validated\n");
		} else if (module == 1002 && command == 101) {
			frame_read = true;
			pr_info(NAME ": frame read completed inside app; image not exported\n");
		}
	}
	return 0;
}

static int __init app_probe_init(void)
{
	struct qcom_scm_qseecom_outcome out;
	u32 existing_id, version;
	int ret, cleanup, command_result = 0;

	if (!run)
		return -EPERM;
	if ((initialize && !detect) || (capture && !initialize) ||
	    (algorithm && !initialize))
		return -EINVAL;
	ret = board_acquire();
	if (ret)
		goto clean;
	ret = identify(false);
	if (ret)
		goto clean;
	if (sensor_id != 1) {
		ret = -ENODEV;
		goto clean;
	}
	/* Existing apps are not ours to stop. Lookup was separately exercised
	 * on the normal kernel; there is no fingerprint service on this image.
	 */
	ret = qcom_scm_qseecom_app_get_id("gfp9608", &existing_id);
	if (ret != -ENOENT) {
		ret = ret ? ret : -EBUSY;
		goto clean;
	}
	if (detect) {
		ret = qcom_scm_qseecom_whitelist_version(&version);
		if (ret)
			goto clean;
		pr_info(NAME ": whitelist version=%x\n", version);
		if (version < 0x400000) {
			ret = -EOPNOTSUPP;
			goto clean;
		}
	}
	ret = prepare_image();
	if (ret)
		goto clean;
	ret = power_on();
	if (ret)
		goto clean;
	ret = qcom_scm_qseecom_app_load_checked(image, G5_MDT_SIZE,
					      G5_IMAGE_SIZE, &out);
	report("load", ret, &out);
	if (out.completion == QCOM_QSEECOM_UNRESOLVED)
		goto retain;
	if (ret)
		goto clean;
	app_id = out.app_id;
	if (detect) {
		command_result = detect_sensor(&out);
		if (out.completion == QCOM_QSEECOM_UNRESOLVED) {
			ret = command_result;
			goto retain;
		}
	}
	ret = qcom_scm_qseecom_app_shutdown_checked(app_id, &out);
	report("shutdown", ret, &out);
	/* A failed shutdown, even terminal, leaves the app owned by us.
	 * Keep sensor power, IRQ ownership and all buffers until reboot.
	 */
	if (ret || out.completion != QCOM_QSEECOM_COMPLETED)
		goto retain;
	app_id = 0;
	ret = command_result;
clean:
	release_image();
	cleanup = board_release();
	if (cleanup) {
		ret = ret ? ret : cleanup;
		goto retain;
	}
	result = ret;
	pr_info(NAME ": result=%d; image released and board restored\n", ret);
	return ret;
retain:
	result = ret ? ret : -EUCLEAN;
	retained = true;
	__module_get(THIS_MODULE);
	pr_err(NAME ": result=%d; module/resources retained; reboot required\n", result);
	return 0;
}

static void __exit app_probe_exit(void)
{
	/* Only a fully cleaned transaction can reach module unload. */
	pr_info(NAME ": unloaded\n");
}

module_init(app_probe_init);
module_exit(app_probe_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Manual OnePlus 8 G5 lifecycle, detection and initialization diagnostic");

// SPDX-License-Identifier: GPL-2.0-only
/* Lookup only: no app load, app command, sensor access or template access. */
#include <linux/errno.h>
#include <linux/init.h>
#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/firmware/qcom/qcom_scm.h>

static int __init fingerprint_lookup_init(void)
{
	static const char * const names[] = {
		"nixos_fp_absent", "keymaster64", "gfp9608", "gfp9638",
	};
	unsigned int i;

	if (!(of_machine_is_compatible("oneplus,instantnoodle") ||
	      of_machine_is_compatible("oneplus,instantnoodlet")) ||
	    !of_machine_is_compatible("qcom,sm8250"))
		return -ENODEV;

	for (i = 0; i < ARRAY_SIZE(names); i++) {
		u32 app_id = 0;
		int ret = qcom_scm_qseecom_app_get_id(names[i], &app_id);

		pr_info("oneplus8_fingerprint_lookup: name=%s status=%d app_id=%u\n",
			names[i], ret, app_id);
		if (i == 0 && ret != -ENOENT)
			return ret ? ret : -EPROTO;
		if (ret && ret != -ENOENT)
			return ret;
	}
	pr_info("oneplus8_fingerprint_lookup: lookup complete; no app commands sent\n");
	return 0;
}

static void __exit fingerprint_lookup_exit(void)
{
	pr_info("oneplus8_fingerprint_lookup: unloaded\n");
}

module_init(fingerprint_lookup_init);
module_exit(fingerprint_lookup_exit);
MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("OnePlus 8 lookup-only Goodix trusted-app diagnostic");

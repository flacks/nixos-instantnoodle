#!/usr/bin/env python3
"""Exercise the production initial-attach policy against libnm/libmm objects."""

import os
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile


source = (Path(sys.argv[1]) / "src/core/devices/wwan/nm-modem-broadband.c").read_text()
start = source.index("create_initial_eps_bearer_properties(")
end = source.index("\n}\n", start) + 3
function = "static MMBearerProperties *\n" + source[start:end]
prefix = """
#include <NetworkManager.h>
#include <libmm-glib.h>
#define nm_streq0(a, b) (g_strcmp0((a), (b)) == 0)
"""
tests = r"""
static void
check_policy(void)
{
    g_autoptr(NMSetting) gsm = nm_setting_gsm_new();
    g_autoptr(MMSimpleConnectProperties) selected = mm_simple_connect_properties_new();
    MMBearerProperties *config;
    NMSettingGsm *setting = NM_SETTING_GSM(gsm);

    /* The selected, resolved data APN is also used for initial attach. */
    mm_simple_connect_properties_set_apn(selected, "first.example");
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV4V6, FALSE);
    g_assert_nonnull(config);
    g_assert_cmpstr(mm_bearer_properties_get_apn(config), ==, "first.example");
    g_assert_cmpuint(mm_bearer_properties_get_ip_type(config), ==, MM_BEARER_IP_FAMILY_IPV4V6);
    g_assert_cmpuint(mm_bearer_properties_get_allowed_auth(config), ==, MM_BEARER_ALLOWED_AUTH_NONE);
    g_object_unref(config);

    /* A subsequent selection follows the new APN and credentials. */
    mm_simple_connect_properties_set_apn(selected, "second.example");
    mm_simple_connect_properties_set_user(selected, "fixture-user");
    mm_simple_connect_properties_set_password(selected, "fixture-password");
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV4, FALSE);
    g_assert_cmpstr(mm_bearer_properties_get_apn(config), ==, "second.example");
    g_assert_cmpstr(mm_bearer_properties_get_user(config), ==, "fixture-user");
    g_assert_cmpstr(mm_bearer_properties_get_password(config), ==, "fixture-password");
    g_assert_cmpuint(mm_bearer_properties_get_allowed_auth(config), ==, MM_BEARER_ALLOWED_AUTH_CHAP);
    g_object_unref(config);

    /* Match the QMI-supported PAP/CHAP mask, avoiding repeated reconfiguration
     * when ModemManager reloads the hardware's narrower authentication mask. */
    mm_simple_connect_properties_set_allowed_auth(selected,
        MM_BEARER_ALLOWED_AUTH_NONE | MM_BEARER_ALLOWED_AUTH_PAP |
        MM_BEARER_ALLOWED_AUTH_CHAP | MM_BEARER_ALLOWED_AUTH_MSCHAP |
        MM_BEARER_ALLOWED_AUTH_MSCHAPV2 | MM_BEARER_ALLOWED_AUTH_EAP);
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV6, FALSE);
    g_assert_cmpuint(mm_bearer_properties_get_allowed_auth(config), ==,
                    MM_BEARER_ALLOWED_AUTH_PAP | MM_BEARER_ALLOWED_AUTH_CHAP);
    g_object_unref(config);

    /* No implicit radio reconfiguration while there are voice calls. */
    g_assert_null(create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                     MM_BEARER_IP_FAMILY_IPV4V6, TRUE));
    /* Other modem plugins keep their existing defaults. */
    g_assert_null(create_initial_eps_bearer_properties(setting, selected, "generic",
                                                     MM_BEARER_IP_FAMILY_IPV4V6, FALSE));
    g_assert_null(create_initial_eps_bearer_properties(setting, selected, NULL,
                                                     MM_BEARER_IP_FAMILY_IPV4V6, FALSE));
    /* Empty/absent data APNs keep network-assigned attach defaults. */
    mm_simple_connect_properties_set_apn(selected, "");
    g_assert_null(create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                     MM_BEARER_IP_FAMILY_IPV4V6, FALSE));
    mm_simple_connect_properties_set_apn(selected, NULL);
    g_assert_null(create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                     MM_BEARER_IP_FAMILY_IPV4V6, FALSE));

    /* Explicit initial-attach settings take precedence, including an empty
     * APN or configure=true with no APN (the operator's default). */
    mm_simple_connect_properties_set_apn(selected, "data.example");
    g_object_set(gsm, "initial-eps-bearer-apn", "attach.example",
                 "initial-eps-bearer-username", "attach-user",
                 "initial-eps-bearer-password", "attach-password", NULL);
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV4V6, TRUE);
    g_assert_cmpstr(mm_bearer_properties_get_apn(config), ==, "attach.example");
    g_assert_cmpstr(mm_bearer_properties_get_user(config), ==, "attach-user");
    g_assert_cmpstr(mm_bearer_properties_get_password(config), ==, "attach-password");
    g_object_unref(config);
    g_object_set(gsm, "initial-eps-bearer-apn", "", NULL);
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV4V6, FALSE);
    g_assert_cmpstr(mm_bearer_properties_get_apn(config), ==, "");
    g_object_unref(config);
    g_object_set(gsm, "initial-eps-bearer-apn", NULL,
                 "initial-eps-bearer-username", NULL,
                 "initial-eps-bearer-password", NULL,
                 "initial-eps-bearer-configure", TRUE, NULL);
    config = create_initial_eps_bearer_properties(setting, selected, "qcom-soc",
                                                 MM_BEARER_IP_FAMILY_IPV4V6, FALSE);
    g_assert_null(mm_bearer_properties_get_apn(config));
    g_object_unref(config);

    /* None of the derivation writes back into the user's connection. */
    g_assert_null(nm_setting_gsm_get_apn(setting));
    g_assert_null(nm_setting_gsm_get_initial_eps_apn(setting));
}

int
main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/wwan/initial-eps/selected-profile", check_policy);
    return g_test_run();
}
"""
flags = shlex.split(
    subprocess.check_output(
        ["pkg-config", "--cflags", "--libs", "libnm", "mm-glib"], text=True
    )
)
with tempfile.TemporaryDirectory(
    prefix="nm-initial-eps-", dir=os.getenv("TMPDIR", "/dev/shm")
) as directory:
    program, binary = Path(directory) / "test.c", Path(directory) / "test"
    program.write_text(prefix + function + tests)
    subprocess.run(
        [
            os.getenv("CC", "cc"),
            "-std=gnu11",
            "-Wall",
            "-Werror",
            str(program),
            "-o",
            str(binary),
            *flags,
        ],
        check=True,
    )
    subprocess.run([str(binary)], check=True)

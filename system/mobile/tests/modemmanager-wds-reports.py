#!/usr/bin/env python3
"""Verify all unused bearer-report subscriptions are explicitly disabled."""
import os
import resource
from pathlib import Path
import shlex
import subprocess
import sys
import tempfile

resource.setrlimit(resource.RLIMIT_CORE, (0, 0))

source = (Path(sys.argv[1]) / "src/mm-bearer-qmi.c").read_text()
start = source.index("event_report_input_new (")
end = source.index("\n}\n", start) + 3
function = "static QmiMessageWdsSetEventReportInput *\n" + source[start:end]
checks = r"""
#define CHECK(name, wanted) do { \
    gboolean value = !(wanted); \
    g_assert_true (qmi_message_wds_set_event_report_input_get_##name (input, &value, NULL)); \
    g_assert_cmpint (value, ==, wanted); \
} while (0)
int main (void)
{
    QmiMessageWdsSetEventReportInput *input = event_report_input_new ();
    guint8 mip = TRUE;
    CHECK(dormancy_status, FALSE);
    CHECK(extended_data_bearer_technology, FALSE);
    CHECK(limited_data_system_status, FALSE);
    CHECK(uplink_flow_control, FALSE);
    CHECK(data_systems, FALSE);
    CHECK(evdo_pm_change, FALSE);
    CHECK(preferred_data_system, FALSE);
    CHECK(data_call_status, FALSE);
    CHECK(current_data_bearer_technology, FALSE);
    CHECK(data_bearer_technology, FALSE);
    CHECK(channel_rate, FALSE);
    g_assert_true (qmi_message_wds_set_event_report_input_get_mip_status (input, &mip, NULL));
    g_assert_cmpuint (mip, ==, FALSE);
    qmi_message_wds_set_event_report_input_unref (input);
    return 0;
}
"""
with tempfile.TemporaryDirectory(prefix="wds-reports-") as tmp:
    c = Path(tmp) / "check.c"
    c.write_text("#include <libqmi-glib.h>\n" + function + checks)
    flags = shlex.split(subprocess.check_output(["pkg-config", "--cflags", "--libs", "qmi-glib"], text=True))
    exe = str(Path(tmp) / "check")
    subprocess.run(shlex.split(os.environ.get("CC", "cc")) + ["-Wall", "-Wextra", "-Werror", str(c), "-o", exe] + flags, check=True)
    subprocess.run([exe], check=True)
print("WDS input: all twelve unused bearer-report subscriptions explicitly disabled")

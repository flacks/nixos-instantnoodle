#!/usr/bin/env python3
"""Check actual SMS builders and transport callback without sending messages."""

import os
from pathlib import Path
import re
import shlex
import subprocess
import sys
import tempfile
import textwrap

path = Path(sys.argv[1])
source = (path / "src/mm-sms-qmi.c" if path.is_dir() else path).read_text()


def section(function, start, end):
    offset = source.index(function + " (")
    first = source.index(start, offset)
    return source[first : source.index(end, first)]


raw = section("sms_send_generic", "    input = ", "    qmi_client_wms_raw_send (")
stored = section(
    "sms_send_from_storage",
    "    input = ",
    "    qmi_client_wms_send_from_memory_storage (",
)
callback = ""
if "sms_transport_ready (" in source:
    start = source.index("sms_transport_ready (")
    callback = "static void\n" + source[start : source.index("\n}\n", start) + 3]

prefix = r"""
#include <libqmi-glib.h>
#include <stdio.h>
typedef struct { gboolean gpp; guint index; } MMSmsPart;
typedef struct { int ignored; } MMBaseSms;
typedef struct { gboolean use_ims; GList *current; } SmsSendContext;
#define MM_SMS_PART_IS_3GPP(part) ((part)->gpp)
#define mm_base_sms_get_storage(self) QMI_WMS_STORAGE_TYPE_UIM
#define mm_sms_storage_to_qmi_storage_type(storage) (storage)
#define mm_sms_part_get_index(part) ((part)->index)
static guint failed, checks;
static void check(gboolean condition, const char *name)
{
    checks++;
    if (!condition) { fprintf(stderr, "FAIL: %s\n", name); failed++; }
}
"""
program = (
    prefix
    + """
static void check_builders(gboolean ims)
{
    MMSmsPart part = { TRUE, 3 };
    GList link = { .data = &part };
    SmsSendContext context = { ims, &link }, *ctx = &context;
    MMBaseSms *self = NULL;
    gboolean selected = FALSE, present;
    GArray *array = g_array_new(FALSE, FALSE, sizeof(guint8));
    (void)self;
    {
        QmiMessageWmsRawSendInput *input;
"""
    + textwrap.indent(raw, "    ")
    + """
        present = qmi_message_wms_raw_send_input_get_sms_on_ims(input, &selected, NULL);
        check(ims ? (present && selected) : !present, "raw SMS transport field");
        qmi_message_wms_raw_send_input_unref(input);
    }
    {
        QmiMessageWmsSendFromMemoryStorageInput *input;
"""
    + textwrap.indent(stored, "    ")
    + """
        present = qmi_message_wms_send_from_memory_storage_input_get_sms_on_ims(input, &selected, NULL);
        check(ims ? (present && selected) : !present, "stored SMS transport field");
        qmi_message_wms_send_from_memory_storage_input_unref(input);
    }
    g_array_unref(array);
}
"""
)
if callback:
    program += r"""
typedef struct { gboolean available, success, field; QmiWmsNWRegistration status; } TestOutput;
static TestOutput response;
static guint sends;
static SmsSendContext context;
static void test_output_unref(TestOutput *out) { (void)out; }
G_DEFINE_AUTOPTR_CLEANUP_FUNC(TestOutput, test_output_unref)
#define QmiMessageWmsGetTransportNetworkRegistrationStatusOutput TestOutput
static TestOutput *test_finish(QmiClientWms *client, GAsyncResult *res, GError **error)
{ (void)client; (void)res; (void)error; return response.available ? &response : NULL; }
static gboolean test_result(TestOutput *out, GError **error)
{ (void)error; return out->success; }
static gboolean test_status(TestOutput *out, QmiWmsNWRegistration *status, GError **error)
{ (void)error; *status = out->status; return out->field; }
#define qmi_client_wms_get_transport_network_registration_status_finish test_finish
#define qmi_message_wms_get_transport_network_registration_status_output_get_result test_result
#define qmi_message_wms_get_transport_network_registration_status_output_get_registration_status test_status
#define g_task_get_task_data(task) (&context)
static void sms_send_next_part(GTask *task) { (void)task; sends++; }
"""
    program += callback
    program += r"""
static void check_status(gboolean available, gboolean success, gboolean field,
                         QmiWmsNWRegistration status, gboolean expected)
{
    response = (TestOutput){ available, success, field, status };
    context.use_ims = !expected;
    sends = 0;
    sms_transport_ready(NULL, NULL, NULL);
    check(context.use_ims == expected, "transport selection");
    check(sends == 1, "continue exactly once, no duplicate submission");
}
"""
program += "int main(void) { check_builders(FALSE); check_builders(TRUE);\n"
if callback:
    program += """
    for (int status = 0; status <= 4; status++)
        check_status(TRUE, TRUE, TRUE, status, status == 4);
    check_status(FALSE, TRUE, TRUE, 4, FALSE);
    check_status(TRUE, FALSE, TRUE, 4, FALSE);
    check_status(TRUE, TRUE, FALSE, 4, FALSE);
"""
    # Only 3GPP is allowed to query/select IMS; existing CDMA flow remains direct.
    assert re.search(
        r"if \(MM_SMS_PART_IS_3GPP .*?qmi_client_wms_get_transport_network_registration_status.*?return;\s*}\s*#endif\s*sms_send_next_part",
        source,
        re.S,
    )
    assert "ctx->use_ims" in raw and "ctx->use_ims" in stored
program += 'printf("SMS IMS: %u checks, %u failures\\n", checks, failed); return failed ? 1 : 0; }\n'
flags = shlex.split(
    subprocess.check_output(["pkg-config", "--cflags", "--libs", "qmi-glib"], text=True)
)
with tempfile.TemporaryDirectory(
    prefix="sms-ims-", dir=os.getenv("TMPDIR", "/dev/shm")
) as directory:
    c = Path(directory) / "test.c"
    exe = Path(directory) / "test"
    c.write_text(program)
    subprocess.run(
        [
            *shlex.split(os.getenv("CC", "cc")),
            "-Wall",
            "-Werror",
            str(c),
            "-o",
            str(exe),
            *flags,
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)

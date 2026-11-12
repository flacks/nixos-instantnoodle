/* SPDX-License-Identifier: GPL-2.0-or-later
 * Diagnostic: bind and read on the same QRTR client. No settings writes,
 * calls, messages, or subscriber identifiers. Binding is client-local.
 */
#include <libqmi-glib.h>
#include <libqrtr-glib.h>
#include <stdlib.h>

static GMainLoop *loop;
static QrtrBus *bus;
static QmiDevice *device;
static QmiClient *client;
static guint32 binding;
static int result;

static void report_error(const char *step, GError *error)
{
    g_print("%s: error-domain=%s code=%d\n", step,
            error ? g_quark_to_string(error->domain) : "unknown",
            error ? error->code : -1);
    result = 1;
}

static void released(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    (void)unused;
    if (!qmi_device_release_client_finish(QMI_DEVICE(source), res, &error))
        report_error("release", error);
    g_main_loop_quit(loop);
}

static void finish(void)
{
    if (client)
        qmi_device_release_client(device, client, QMI_DEVICE_RELEASE_CLIENT_FLAGS_RELEASE_CID,
                                  5, NULL, released, NULL);
    else
        g_main_loop_quit(loop);
}

static void services_ready(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageImsaGetImsServicesStatusOutput) out = NULL;
    QmiImsaServiceStatus status;
    (void)unused;
    out = qmi_client_imsa_get_ims_services_status_finish(QMI_CLIENT_IMSA(source), res, &error);
    if (!out || !qmi_message_imsa_get_ims_services_status_output_get_result(out, &error)) {
        report_error("services", error);
    } else {
        if (qmi_message_imsa_get_ims_services_status_output_get_ims_sms_service_status(out, &status, NULL))
            g_print("sms-service: %s\n", qmi_imsa_service_status_get_string(status));
        if (qmi_message_imsa_get_ims_services_status_output_get_ims_voice_service_status(out, &status, NULL))
            g_print("voice-service: %s\n", qmi_imsa_service_status_get_string(status));
    }
    finish();
}

static void registration_ready(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageImsaGetImsRegistrationStatusOutput) out = NULL;
    QmiImsaImsRegistrationStatus status;
    QmiImsaRegistrationTechnology technology;
    guint16 code;
    (void)unused;
    out = qmi_client_imsa_get_ims_registration_status_finish(QMI_CLIENT_IMSA(source), res, &error);
    if (!out || !qmi_message_imsa_get_ims_registration_status_output_get_result(out, &error)) {
        report_error("registration", error);
    } else {
        if (qmi_message_imsa_get_ims_registration_status_output_get_ims_registration_status(out, &status, NULL))
            g_print("registration: %s\n", qmi_imsa_ims_registration_status_get_string(status));
        if (qmi_message_imsa_get_ims_registration_status_output_get_ims_registration_technology(out, &technology, NULL))
            g_print("technology: %s\n", qmi_imsa_registration_technology_get_string(technology));
        if (qmi_message_imsa_get_ims_registration_status_output_get_ims_registration_error_code(out, &code, NULL))
            g_print("registration-error-code: %u\n", code);
    }
    qmi_client_imsa_get_ims_services_status(QMI_CLIENT_IMSA(client), NULL, 8, NULL, services_ready, NULL);
}

static void bind_ready(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageImsaBindOutput) out = NULL;
    (void)unused;
    out = qmi_client_imsa_bind_finish(QMI_CLIENT_IMSA(source), res, &error);
    if (!out || !qmi_message_imsa_bind_output_get_result(out, &error)) {
        report_error("bind", error);
        finish();
        return;
    }
    g_print("bind: success (value %u)\n", binding);
    qmi_client_imsa_get_ims_registration_status(QMI_CLIENT_IMSA(client), NULL, 8, NULL,
                                               registration_ready, NULL);
}

static void allocated(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageImsaBindInput) input = NULL;
    (void)unused;
    client = qmi_device_allocate_client_finish(QMI_DEVICE(source), res, &error);
    if (!client) {
        report_error("allocate", error);
        finish();
        return;
    }
    input = qmi_message_imsa_bind_input_new();
    qmi_message_imsa_bind_input_set_binding(input, binding, NULL);
    qmi_client_imsa_bind(QMI_CLIENT_IMSA(client), input, 8, NULL, bind_ready, NULL);
}

static void opened(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    (void)unused;
    if (!qmi_device_open_finish(QMI_DEVICE(source), res, &error)) {
        report_error("open", error);
        finish();
        return;
    }
    qmi_device_allocate_client(device, QMI_SERVICE_IMSA, QMI_CID_NONE, 8, NULL, allocated, NULL);
}

static void created(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    (void)source;
    (void)unused;
    device = qmi_device_new_finish(res, &error);
    if (!device) {
        report_error("create", error);
        finish();
        return;
    }
    qmi_device_open(device, QMI_DEVICE_OPEN_FLAGS_NONE, 8, NULL, opened, NULL);
}

static void bus_ready(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    QrtrNode *node;
    (void)source;
    (void)unused;
    bus = qrtr_bus_new_finish(res, &error);
    if (!bus) {
        report_error("bus", error);
        finish();
        return;
    }
    node = qrtr_bus_peek_node(bus, 3);
    if (!node) {
        g_print("node 3: absent\n");
        result = 1;
        finish();
        return;
    }
    qmi_device_new_from_node(node, NULL, created, NULL);
}

int main(int argc, char **argv)
{
    guint64 value;
    if (argc != 2 || !g_ascii_string_to_unsigned(argv[1], 10, 0, 2, &value, NULL)) {
        g_printerr("Usage: oneplus8-imsa-bound-status BINDING (0..2)\n");
        return 2;
    }
    binding = (guint32)value;
    loop = g_main_loop_new(NULL, FALSE);
    qrtr_bus_new(1000, NULL, bus_ready, NULL);
    g_main_loop_run(loop);
    g_clear_object(&client);
    g_clear_object(&device);
    g_clear_object(&bus);
    g_main_loop_unref(loop);
    return result;
}

/* SPDX-License-Identifier: GPL-2.0-or-later
 * Watch outgoing alert indications on a dedicated SDX55 VOICE client.
 */
#include "status.h"
#include <stdio.h>
#include <libqrtr-glib.h>
#include <stdlib.h>

static GMainLoop *loop;
static QrtrBus *bus;
static QmiDevice *device;
static QmiClient *client;
static guint32 duration;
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
    else
        g_print("released\n");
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

static gboolean stop_observer(gpointer unused)
{
    (void)unused;
    finish();
    return G_SOURCE_REMOVE;
}

static void report_status(QmiDevice *dev, QmiMessage *message, gpointer unused)
{
    guint16 size = 0, len = 0;
    const guint8 *calls, *alerts;
    (void)dev;
    (void)unused;
    if (!qmi_message_is_indication(message) ||
        qmi_message_get_service(message) != QMI_SERVICE_VOICE ||
        qmi_message_get_message_id(message) != 0x002e)
        return;
    calls = qmi_message_get_raw_tlv(message, 0x01, &size);
    alerts = qmi_message_get_raw_tlv(message, 0x12, &len);
    const char *state = status(calls, size, alerts, len);
    g_print("%s\n", state);
    if (g_str_has_prefix(state, "ringing ") || !strcmp(state, "active")) {
        guint16 audio_len = 0, status_len = 0;
        const guint8 *audio = qmi_message_get_raw_tlv(message, 0x1b, &audio_len);
        const guint8 *info = qmi_message_get_raw_tlv(message, 0x29, &status_len);
        g_print("media legs=%u direction=%s state=%s\n", calls[0],
                media_state(calls, size, audio, audio_len, FALSE),
                media_state(calls, size, info, status_len, TRUE));
    }
}

static void registered(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageVoiceIndicationRegisterOutput) out = NULL;
    (void)unused;
    out = qmi_client_voice_indication_register_finish(QMI_CLIENT_VOICE(source), res, &error);
    if (!out || !qmi_message_voice_indication_register_output_get_result(out, &error)) {
        report_error("register", error);
        finish();
        return;
    }
    g_print("ready duration=%u\n", duration);
    g_timeout_add_seconds(duration, stop_observer, NULL);
}

static void allocated(GObject *source, GAsyncResult *res, gpointer unused)
{
    g_autoptr(GError) error = NULL;
    g_autoptr(QmiMessageVoiceIndicationRegisterInput) input = NULL;
    (void)unused;
    client = qmi_device_allocate_client_finish(QMI_DEVICE(source), res, &error);
    if (!client) {
        report_error("allocate", error);
        finish();
        return;
    }
    g_signal_connect(device, QMI_DEVICE_SIGNAL_INDICATION, G_CALLBACK(report_status), NULL);
    input = qmi_message_voice_indication_register_input_new();
    qmi_message_voice_indication_register_input_set_call_notification_events(input, TRUE, NULL);
    qmi_client_voice_indication_register(QMI_CLIENT_VOICE(client), input, 8, NULL, registered, NULL);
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
    qmi_device_allocate_client(device, QMI_SERVICE_VOICE, QMI_CID_NONE, 8, NULL, allocated, NULL);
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
    if (argc != 2 || !g_ascii_string_to_unsigned(argv[1], 10, 30, 120, &value, NULL)) {
        g_printerr("Usage: oneplus8-ringback-status SECONDS (30..120)\n");
        return 2;
    }
    setvbuf(stdout, NULL, _IOLBF, 0);
    duration = (guint32)value;
    loop = g_main_loop_new(NULL, FALSE);
    qrtr_bus_new(1000, NULL, bus_ready, NULL);
    g_main_loop_run(loop);
    g_clear_object(&client);
    g_clear_object(&device);
    g_clear_object(&bus);
    g_main_loop_unref(loop);
    return result;
}

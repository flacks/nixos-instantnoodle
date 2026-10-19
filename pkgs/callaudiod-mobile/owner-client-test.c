/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Real owner/controller/client over SOCK_SEQPACKET. Only Pulse and modem
 * discovery are deferred fixtures; request validation and framing are real. */
#include "route-owner.h"
#include "cad-pulse.h"

#include <errno.h>
#include <glib/gstdio.h>
#include <json-glib/json-glib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

struct _CadCallWatch {
    GObject parent;
};
G_DEFINE_TYPE(CadCallWatch, cad_call_watch, G_TYPE_OBJECT)
static void cad_call_watch_class_init(CadCallWatchClass *klass)
{
    g_signal_new("changed", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL, NULL,
                 G_TYPE_NONE, 0);
}
static void cad_call_watch_init(CadCallWatch *self) {}
const char *cad_call_watch_get_path(CadCallWatch *self)
{
    return "/org/freedesktop/ModemManager1/Call/7";
}
const char *cad_call_watch_get_owner(CadCallWatch *self) { return ":1.7"; }
const char *cad_call_watch_get_live_path(CadCallWatch *self)
{
    return cad_call_watch_get_path(self);
}
guint64 cad_call_watch_get_call_serial(CadCallWatch *self, const char *path)
{
    return path && !g_strcmp0(path, cad_call_watch_get_path(self)) ? 1 : 0;
}
guint64 cad_call_watch_get_epoch(CadCallWatch *self) { return 1; }
gboolean cad_call_watch_is_ready(CadCallWatch *self) { return TRUE; }

static CallAudioMode mode = CALL_AUDIO_MODE_CALL;
static CallAudioSpeakerState speaker = CALL_AUDIO_SPEAKER_OFF;
static CallAudioMicState mic = CALL_AUDIO_MIC_ON;
static CadOperation *pending_native;

static gboolean native_complete(gpointer data)
{
    CadOperation *op = data;
    guint value = GPOINTER_TO_UINT(op->value);
    g_assert_true(op == pending_native);
    pending_native = NULL;
    if (op->type == CAD_OPERATION_SELECT_MODE)
        mode = value;
    else if (op->type == CAD_OPERATION_ENABLE_SPEAKER)
        speaker = value ? CALL_AUDIO_SPEAKER_ON : CALL_AUDIO_SPEAKER_OFF;
    else if (op->type == CAD_OPERATION_MUTE_MIC)
        mic = value ? CALL_AUDIO_MIC_OFF : CALL_AUDIO_MIC_ON;
    else
        g_assert_not_reached();
    op->success = TRUE;
    op->callback(op);
    g_free(op);
    return G_SOURCE_REMOVE;
}

static void native_submit(guint value, CadOperation *op)
{
    g_assert_null(pending_native);
    pending_native = op;
    op->value = GUINT_TO_POINTER(value);
    g_idle_add(native_complete, op);
}
void cad_pulse_select_mode(CallAudioMode value, CadOperation *op) { native_submit(value, op); }
void cad_pulse_enable_speaker(gboolean value, CadOperation *op) { native_submit(value, op); }
void cad_pulse_confirm_speaker(gboolean value, CadOperation *op)
{
    g_assert_cmpint(speaker, ==, value ? CALL_AUDIO_SPEAKER_ON : CALL_AUDIO_SPEAKER_OFF);
    native_submit(value, op);
}
void cad_pulse_mute_mic(gboolean value, CadOperation *op) { native_submit(value, op); }
CallAudioMode cad_pulse_get_audio_mode(void) { return mode; }
CallAudioSpeakerState cad_pulse_get_speaker_state(void) { return speaker; }
CallAudioMicState cad_pulse_get_mic_state(void) { return mic; }
guint32 cad_pulse_get_source_id(void) { return 53; }
gboolean cad_pulse_is_idle(void) { return pending_native == NULL; }
pa_context *cad_pulse_get_context(void) { return NULL; }
CadMediaPolicy *cad_pulse_get_media_policy(void) { return NULL; }
guint32 cad_pulse_get_sink_id(void) { return 52; }

static int listener = -1, peer = -1;
static gint64 last_serial;

static void iterate(void)
{
    while (g_main_context_iteration(NULL, FALSE))
        ;
}

static JsonParser *receive_request(const char *operation, const char *parameter)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    char packet[2048];
    ssize_t size = -1;
    JsonParser *parser;
    JsonObject *object;

    do {
        iterate();
        if (peer < 0) {
            peer = accept4(listener, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
            g_assert_true(peer >= 0 || errno == EAGAIN || errno == EWOULDBLOCK);
        }
        if (peer >= 0) {
            size = recv(peer, packet, sizeof(packet), MSG_DONTWAIT);
            if (size >= 0)
                break;
            g_assert_true(errno == EAGAIN || errno == EWOULDBLOCK);
        }
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
    g_assert_cmpint(size, >, 0);
    g_assert_cmpint(size, <, sizeof(packet));
    parser = json_parser_new();
    g_assert_true(json_parser_load_from_data(parser, packet, size, NULL));
    object = json_node_get_object(json_parser_get_root(parser));
    g_assert_nonnull(object);
    g_assert_cmpuint(json_object_get_size(object), ==, parameter ? 3 : 2);
    g_assert_cmpstr(json_object_get_string_member(object, "operation"), ==, operation);
    g_assert_cmpint(json_object_get_int_member(object, "serial"), ==, last_serial + 1);
    last_serial++;
    if (parameter)
        g_assert_true(json_object_has_member(object, parameter));
    return parser;
}

static void acknowledge(const char *phase)
{
    g_autofree char *packet = g_strdup_printf(
        "{\"serial\":%" G_GINT64_FORMAT ",\"success\":true,\"phase\":\"%s\"}", last_serial, phase);
    g_assert_cmpint(send(peer, packet, strlen(packet), MSG_NOSIGNAL), ==, strlen(packet));
}

static gboolean selected_done, selected_success, default_done;
static void selected(GObject *object, GAsyncResult *result, gpointer data)
{
    selected_success = cad_route_owner_select_finish(CAD_ROUTE_OWNER(object), result, NULL);
    selected_done = TRUE;
}
static void default_complete(CadOperation *op)
{
    g_assert_true(op->success);
    default_done = TRUE;
}

static void wait_for_route(CadRouteOwner *owner, CadRoute route)
{
    gint64 deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    do {
        iterate();
        if (cad_route_owner_get_route(owner) == route)
            return;
        g_usleep(1000);
    } while (g_get_monotonic_time() < deadline);
    g_assert_cmpint(cad_route_owner_get_route(owner), ==, route);
}

static void test_owner_client(void)
{
    g_autofree char *directory = NULL;
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    CadCallWatch *watch;
    CadRouteOwner *owner;
    CadOperation *op;
    JsonParser *request;
    gint64 deadline;

    directory = g_dir_make_tmp("cad-owner-client-XXXXXX", NULL);
    g_assert_nonnull(directory);
    g_assert_cmpint(g_snprintf(address.sun_path, sizeof(address.sun_path), "%s/control", directory),
                    <, sizeof(address.sun_path));
    listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    g_assert_cmpint(listener, >=, 0);
    g_assert_cmpint(bind(listener, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(listener, 1), ==, 0);
    watch = g_object_new(CAD_TYPE_CALL_WATCH, NULL);
    owner = cad_route_owner_new(watch, address.sun_path, getuid());

    request = receive_request("bind", "call");
    g_assert_cmpstr(
        json_object_get_string_member(json_node_get_object(json_parser_get_root(request)), "call"),
        ==, "/org/freedesktop/ModemManager1/Call/7");
    g_object_unref(request);
    acknowledge("phone");
    wait_for_route(owner, CAD_ROUTE_EARPIECE);

    cad_route_owner_select_async(owner, "speaker", selected, NULL);
    request = receive_request("quiesce", NULL);
    g_object_unref(request);
    acknowledge("quiesced");
    request = receive_request("restore", NULL);
    g_object_unref(request);
    acknowledge("phone");
    request = receive_request("mute", "muted");
    g_assert_false(json_object_get_boolean_member(
        json_node_get_object(json_parser_get_root(request)), "muted"));
    g_object_unref(request);
    acknowledge("phone");
    wait_for_route(owner, CAD_ROUTE_SPEAKER);
    iterate();
    g_assert_true(selected_done);
    g_assert_true(selected_success);

    op = g_new0(CadOperation, 1);
    op->type = CAD_OPERATION_SELECT_MODE;
    op->value = GUINT_TO_POINTER(CALL_AUDIO_MODE_DEFAULT);
    op->callback = default_complete;
    g_assert_true(cad_route_owner_handle(owner, op));
    request = receive_request("release", NULL);
    g_object_unref(request);
    acknowledge("closed");
    deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!default_done && g_get_monotonic_time() < deadline) {
        iterate();
        g_usleep(1000);
    }
    g_assert_true(default_done);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_cmpint(mode, ==, CALL_AUDIO_MODE_DEFAULT);
    g_assert_cmpint(last_serial, ==, 5);

    /* Reproduce the executor finishing before the next desktop hangup
     * dispatch, using the actual authenticated seqpacket client and owner.
     */
    g_object_unref(owner);
    iterate();
    close(peer);
    peer = -1;
    last_serial = 0;
    default_done = FALSE;
    mode = CALL_AUDIO_MODE_CALL;
    speaker = CALL_AUDIO_SPEAKER_OFF;
    mic = CALL_AUDIO_MIC_ON;
    owner = cad_route_owner_new(watch, address.sun_path, getuid());
    request = receive_request("bind", "call");
    g_object_unref(request);
    acknowledge("phone");
    wait_for_route(owner, CAD_ROUTE_EARPIECE);
    const char *drain = "{\"event\":\"drained\",\"serial\":1}";
    g_assert_cmpint(send(peer, drain, strlen(drain), MSG_NOSIGNAL), ==, strlen(drain));
    close(peer);
    peer = -1;
    op = g_new0(CadOperation, 1);
    op->type = CAD_OPERATION_SELECT_MODE;
    op->value = GUINT_TO_POINTER(CALL_AUDIO_MODE_DEFAULT);
    op->callback = default_complete;
    g_assert_true(cad_route_owner_handle(owner, op));
    deadline = g_get_monotonic_time() + 3 * G_TIME_SPAN_SECOND;
    while (!default_done && g_get_monotonic_time() < deadline) {
        iterate();
        g_usleep(1000);
    }
    g_assert_true(default_done);
    g_assert_false(cad_route_owner_is_engaged(owner));
    g_assert_cmpint(mode, ==, CALL_AUDIO_MODE_DEFAULT);
    g_object_unref(owner);
    g_object_unref(watch);
    iterate();
    if (peer >= 0)
        close(peer);
    close(listener);
    g_assert_cmpint(g_unlink(address.sun_path), ==, 0);
    g_assert_cmpint(g_rmdir(directory), ==, 0);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add_func("/owner-client/native-route-wire", test_owner_client);
    return g_test_run();
}

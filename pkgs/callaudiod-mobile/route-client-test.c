/* SPDX-License-Identifier: GPL-3.0-or-later */
/* Include the real implementation to advance its deadline source in the
 * timeout test without waiting thirty seconds or exposing a test-only API.
 */
#include "route-client.c"

#include <glib/gstdio.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <errno.h>

typedef struct {
    char *directory;
    char *path;
    int listener;
    int peer;
    CadRouteClient *client;
    gboolean completed;
    gboolean drained;
    gboolean success;
    GError *error;
} Fixture;

static void setup(Fixture *f, gconstpointer unused)
{
    struct sockaddr_un address = {.sun_family = AF_UNIX};
    const char *build = g_getenv("NIX_BUILD_TOP");
    g_autofree char *pattern =
        g_build_filename(build ? build : "/dev/shm", "callaudio-route-XXXXXX", NULL);

    (void)unused;
    f->directory = g_mkdtemp(g_steal_pointer(&pattern));
    g_assert_nonnull(f->directory);
    f->path = g_build_filename(f->directory, "control", NULL);
    g_assert_cmpuint(strlen(f->path), <, sizeof(address.sun_path));
    g_strlcpy(address.sun_path, f->path, sizeof(address.sun_path));
    f->listener = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
    g_assert_cmpint(f->listener, >=, 0);
    g_assert_cmpint(bind(f->listener, (struct sockaddr *)&address, sizeof(address)), ==, 0);
    g_assert_cmpint(listen(f->listener, 1), ==, 0);
    f->client = cad_route_client_new(f->path, getuid(), &f->error);
    g_assert_no_error(f->error);
    f->peer = accept4(f->listener, NULL, NULL, SOCK_CLOEXEC | SOCK_NONBLOCK);
    g_assert_cmpint(f->peer, >=, 0);
}

static void teardown(Fixture *f, gconstpointer unused)
{
    (void)unused;
    if (f->client)
        cad_route_client_close(f->client);
    while (g_main_context_iteration(NULL, FALSE))
        ;
    g_clear_object(&f->client);
    if (f->peer >= 0)
        close(f->peer);
    close(f->listener);
    g_unlink(f->path);
    g_rmdir(f->directory);
    g_free(f->path);
    g_free(f->directory);
    g_clear_error(&f->error);
}

static void completed(GObject *object, GAsyncResult *result, gpointer data)
{
    Fixture *f = data;
    f->success = cad_route_client_request_finish(CAD_ROUTE_CLIENT(object), result, &f->error);
    f->completed = TRUE;
}

static void request_bind(Fixture *f)
{
    GVariantBuilder builder;
    g_variant_builder_init(&builder, G_VARIANT_TYPE_VARDICT);
    g_variant_builder_add(&builder, "{sv}", "call",
                          g_variant_new_string("/org/freedesktop/ModemManager1/Call/1"));
    g_autoptr(GVariant) parameters = g_variant_ref_sink(g_variant_builder_end(&builder));
    cad_route_client_request(f->client, "bind", parameters, completed, f);
    g_assert_false(f->completed);
}

static void wait_completed(Fixture *f)
{
    gint64 deadline = g_get_monotonic_time() + 2 * G_TIME_SPAN_SECOND;
    while (!f->completed && g_get_monotonic_time() < deadline) {
        g_main_context_iteration(NULL, FALSE);
        g_usleep(1000);
    }
    g_assert_true(f->completed);
}

static void consume(Fixture *f)
{
    char data[2048];
    g_assert_cmpint(recv(f->peer, data, sizeof(data), 0), >, 0);
}

static void reply(Fixture *f, const char *packet)
{
    g_assert_cmpint(send(f->peer, packet, strlen(packet), MSG_NOSIGNAL), ==,
                    (gssize)strlen(packet));
}

static void test_roundtrip(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    g_assert_true(f->success);
    g_assert_no_error(f->error);
    f->completed = FALSE;
    g_autoptr(GVariant) empty =
        g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(f->client, "release", empty, completed, f);
    consume(f);
    reply(f, "{\"serial\":2,\"success\":true,\"phase\":\"closed\"}");
    wait_completed(f);
    g_assert_true(f->success);
    char byte;
    g_assert_cmpint(recv(f->peer, &byte, 1, 0), ==, 0);
}

static void test_invalid_reply(Fixture *f, gconstpointer packet)
{
    request_bind(f);
    consume(f);
    reply(f, packet);
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
}

static void test_disconnect(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    close(f->peer);
    f->peer = -1;
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_CONNECTION_CLOSED);
    g_assert_false(cad_route_client_is_drained(f->client));
}

static void drained(CadRouteClient *client, gpointer data)
{
    Fixture *f = data;
    f->drained = TRUE;
    g_assert_true(cad_route_client_is_drained(client));
}

static void test_drained_during_request(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    g_assert_true(f->success);
    f->completed = FALSE;
    g_autoptr(GVariant) empty =
        g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(f->client, "quiesce", empty, completed, f);
    consume(f);
    g_signal_connect(f->client, "drained", G_CALLBACK(drained), f);
    /* The call ended before the pending command completed. */
    reply(f, "{\"event\":\"drained\",\"serial\":1}");
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_CLOSED);
    g_assert_true(f->drained);
}

static void test_drained_before_release(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    g_assert_true(f->success);
    f->completed = FALSE;
    g_clear_error(&f->error);
    g_signal_connect(f->client, "drained", G_CALLBACK(drained), f);
    /* The executor finishes hangup cleanup before the desktop dispatches its
     * readable socket. Release then races the peer's already-completed close.
     */
    reply(f, "{\"event\":\"drained\",\"serial\":1}");
    close(f->peer);
    f->peer = -1;
    g_autoptr(GVariant) empty =
        g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(f->client, "release", empty, completed, f);
    wait_completed(f);
    g_assert_true(f->drained);
    g_assert_true(cad_route_client_is_drained(f->client));
}

static void test_drained_during_orderly_shutdown(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    g_assert_true(f->success);
    f->completed = FALSE;
    g_signal_connect(f->client, "drained", G_CALLBACK(drained), f);
    g_autoptr(GVariant) empty =
        g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(f->client, "release", empty, completed, f);
    /* The executor half-closes after cleanup, then consumes the late release
     * before closing. An immediate close with that packet unread discards
     * the positive receipt on Linux. */
    reply(f, "{\"event\":\"drained\",\"serial\":1}");
    g_assert_cmpint(shutdown(f->peer, SHUT_WR), ==, 0);
    consume(f);
    close(f->peer);
    f->peer = -1;
    wait_completed(f);
    g_assert_true(f->drained);
    g_assert_true(cad_route_client_is_drained(f->client));
}

static void test_release_after_unconfirmed_close(Fixture *f, gconstpointer packet)
{
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    f->completed = FALSE;
    if (packet)
        reply(f, packet);
    close(f->peer);
    f->peer = -1;
    g_autoptr(GVariant) empty =
        g_variant_ref_sink(g_variant_new_array(G_VARIANT_TYPE("{sv}"), NULL, 0));
    cad_route_client_request(f->client, "release", empty, completed, f);
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_nonnull(f->error);
    g_assert_false(cad_route_client_is_drained(f->client));
}

static void release_on_drain(CadRouteClient *client, gpointer data)
{
    Fixture *f = data;
    g_assert_true(cad_route_client_is_drained(client));
    g_clear_object(&f->client);
    f->completed = TRUE;
}

static void test_idle_drain(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    f->completed = FALSE;
    gpointer weak = f->client;
    g_object_add_weak_pointer(G_OBJECT(f->client), &weak);
    g_signal_connect(f->client, "drained", G_CALLBACK(release_on_drain), f);
    reply(f, "{\"event\":\"drained\",\"serial\":1}");
    wait_completed(f);
    g_assert_null(weak);
}

static void test_rejected_request_does_not_advance_drain_serial(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    f->completed = FALSE;
    g_autoptr(GVariant) invalid = g_variant_ref_sink(g_variant_new_parsed("{'muted': <%i>}", 0));
    cad_route_client_request(f->client, "mute", invalid, completed, f);
    wait_completed(f);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT);
    g_clear_error(&f->error);
    f->completed = FALSE;
    g_signal_connect(f->client, "drained", G_CALLBACK(release_on_drain), f);
    reply(f, "{\"event\":\"drained\",\"serial\":1}");
    wait_completed(f);
    g_assert_null(f->client);
}

static void test_unbound_drain(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    reply(f, "{\"event\":\"drained\",\"serial\":0}");
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_INVALID_DATA);
    g_assert_false(cad_route_client_is_drained(f->client));
}

static void test_close_pending(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    cad_route_client_close(f->client);
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_CLOSED);
}

static void test_wrong_peer(Fixture *f, gconstpointer unused)
{
    (void)unused;
    g_autoptr(GError) error = NULL;
    g_autoptr(CadRouteClient) other = cad_route_client_new(f->path, getuid() + 1, &error);
    g_assert_null(other);
    g_assert_error(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED);
}

static void release_on_loss(CadRouteClient *self, gpointer data)
{
    Fixture *f = data;
    g_assert_true(f->client == self);
    g_clear_object(&f->client);
    f->completed = TRUE;
}

static void test_idle_last_reference(Fixture *f, gconstpointer unused)
{
    (void)unused;
    gpointer weak = f->client;
    g_object_add_weak_pointer(G_OBJECT(f->client), &weak);
    g_signal_connect(f->client, "lost", G_CALLBACK(release_on_loss), f);
    close(f->peer);
    f->peer = -1;
    wait_completed(f);
    g_assert_null(weak);
}

static void test_timeout(Fixture *f, gconstpointer unused)
{
    (void)unused;
    request_bind(f);
    consume(f);
    g_source_set_ready_time(f->client->timeout_source, 0);
    wait_completed(f);
    g_assert_false(f->success);
    g_assert_error(f->error, G_IO_ERROR, G_IO_ERROR_TIMED_OUT);
    char byte;
    g_assert_cmpint(recv(f->peer, &byte, 1, 0), ==, 0);
}

static void test_overlapping_request(Fixture *f, gconstpointer unused)
{
    Fixture later = {.client = f->client};
    char byte;
    (void)unused;
    request_bind(f);
    consume(f);
    request_bind(&later);
    wait_completed(&later);
    g_assert_false(later.success);
    g_assert_error(later.error, G_IO_ERROR, G_IO_ERROR_PENDING);
    g_clear_error(&later.error);
    g_assert_cmpint(recv(f->peer, &byte, 1, 0), ==, -1);
    g_assert_cmpint(errno, ==, EAGAIN);
    reply(f, "{\"serial\":1,\"success\":true,\"phase\":\"phone\"}");
    wait_completed(f);
    g_assert_true(f->success);
    g_assert_no_error(f->error);
}

int main(int argc, char **argv)
{
    g_test_init(&argc, &argv, NULL);
    g_test_add("/route-client/roundtrip", Fixture, NULL, setup, test_roundtrip, teardown);
    g_test_add("/route-client/stale-reply", Fixture,
               "{\"serial\":0,\"success\":true,\"phase\":\"phone\"}", setup, test_invalid_reply,
               teardown);
    g_test_add("/route-client/wrong-phase", Fixture,
               "{\"serial\":1,\"success\":true,\"phase\":\"headset\"}", setup, test_invalid_reply,
               teardown);
    g_test_add("/route-client/wrong-type", Fixture,
               "{\"serial\":\"1\",\"success\":true,\"phase\":\"phone\"}", setup, test_invalid_reply,
               teardown);
    g_test_add("/route-client/disconnect", Fixture, NULL, setup, test_disconnect, teardown);
    g_test_add("/route-client/drained-after-invalid", Fixture, NULL, setup,
               test_rejected_request_does_not_advance_drain_serial, teardown);
    g_test_add("/route-client/drained-idle", Fixture, NULL, setup, test_idle_drain, teardown);
    g_test_add("/route-client/drained-unbound", Fixture, NULL, setup, test_unbound_drain, teardown);
    g_test_add("/route-client/drained-pending", Fixture, NULL, setup, test_drained_during_request,
               teardown);
    g_test_add("/route-client/drained-before-release", Fixture, NULL, setup,
               test_drained_before_release, teardown);
    g_test_add("/route-client/drained-during-orderly-shutdown", Fixture, NULL, setup,
               test_drained_during_orderly_shutdown, teardown);
    g_test_add("/route-client/release-after-close", Fixture, NULL, setup,
               test_release_after_unconfirmed_close, teardown);
    g_test_add("/route-client/release-after-stale-drain", Fixture,
               "{\"event\":\"drained\",\"serial\":0}", setup, test_release_after_unconfirmed_close,
               teardown);
    g_test_add("/route-client/close-pending", Fixture, NULL, setup, test_close_pending, teardown);
    g_test_add("/route-client/wrong-peer", Fixture, NULL, setup, test_wrong_peer, teardown);
    g_test_add("/route-client/idle-last-reference", Fixture, NULL, setup, test_idle_last_reference,
               teardown);
    g_test_add("/route-client/timeout", Fixture, NULL, setup, test_timeout, teardown);
    g_test_add("/route-client/overlap", Fixture, NULL, setup, test_overlapping_request, teardown);
    return g_test_run();
}

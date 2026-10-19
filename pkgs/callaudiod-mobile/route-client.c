/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "route-client.h"

#include <gio/gunixsocketaddress.h>
#include <json-glib/json-glib.h>
#include <sys/socket.h>
#include <string.h>

struct _CadRouteClient {
    GObject parent_instance;
    GSocket *socket;
    GSource *read_source;
    GSource *timeout_source;
    GTask *pending;
    gboolean drained;
    gint64 serial;
    char *phase;
    char *expected_phase;
};

G_DEFINE_TYPE(CadRouteClient, cad_route_client, G_TYPE_OBJECT)

static guint lost_signal;
static guint drained_signal;

static void clear_source(GSource **source)
{
    if (*source) {
        g_source_destroy(*source);
        g_clear_pointer(source, g_source_unref);
    }
}

static void disconnect_client(CadRouteClient *self, GIOErrorEnum code, const char *message,
                              gboolean unexpected)
{
    /* Signal handlers may release their last reference. */
    g_autoptr(CadRouteClient) hold = g_object_ref(self);
    gboolean connected = self->socket != NULL;
    clear_source(&self->read_source);
    clear_source(&self->timeout_source);
    if (self->socket) {
        g_socket_close(self->socket, NULL);
        g_clear_object(&self->socket);
    }
    g_clear_pointer(&self->expected_phase, g_free);
    if (self->pending) {
        g_autoptr(GTask) task = g_steal_pointer(&self->pending);
        g_task_return_new_error(task, G_IO_ERROR, code, "%s", message);
    }
    if (unexpected && connected)
        g_signal_emit(self, lost_signal, 0);
}

gboolean cad_route_client_is_drained(CadRouteClient *self)
{
    g_return_val_if_fail(CAD_IS_ROUTE_CLIENT(self), FALSE);
    return self->drained;
}

void cad_route_client_close(CadRouteClient *self)
{
    g_return_if_fail(CAD_IS_ROUTE_CLIENT(self));
    disconnect_client(self, G_IO_ERROR_CLOSED, "Route owner closed", FALSE);
}

static void cad_route_client_dispose(GObject *object)
{
    CadRouteClient *self = CAD_ROUTE_CLIENT(object);
    clear_source(&self->read_source);
    clear_source(&self->timeout_source);
    g_clear_object(&self->socket);
    G_OBJECT_CLASS(cad_route_client_parent_class)->dispose(object);
}

static void cad_route_client_finalize(GObject *object)
{
    CadRouteClient *self = CAD_ROUTE_CLIENT(object);
    g_free(self->phase);
    g_free(self->expected_phase);
    G_OBJECT_CLASS(cad_route_client_parent_class)->finalize(object);
}

static void cad_route_client_class_init(CadRouteClientClass *klass)
{
    G_OBJECT_CLASS(klass)->dispose = cad_route_client_dispose;
    G_OBJECT_CLASS(klass)->finalize = cad_route_client_finalize;
    lost_signal = g_signal_new("lost", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL, NULL,
                               NULL, G_TYPE_NONE, 0);
    drained_signal = g_signal_new("drained", G_TYPE_FROM_CLASS(klass), G_SIGNAL_RUN_LAST, 0, NULL,
                                  NULL, NULL, G_TYPE_NONE, 0);
}

static void cad_route_client_init(CadRouteClient *self) { self->phase = g_strdup("unbound"); }

static gboolean member_type(JsonObject *object, const char *name, GType type)
{
    JsonNode *node = json_object_get_member(object, name);
    return node && JSON_NODE_HOLDS_VALUE(node) && json_node_get_value_type(node) == type;
}

static gboolean receive_packet(GSocket *socket, GIOCondition condition, gpointer data)
{
    CadRouteClient *self = data;
    g_autoptr(GError) error = NULL;
    g_autoptr(JsonParser) parser = json_parser_new();
    g_autoptr(GTask) task = NULL;
    char packet[2048];
    GInputVector vector = {.buffer = packet, .size = sizeof(packet)};
    gint flags = 0;
    gssize length;
    gboolean released;
    JsonNode *root;
    JsonObject *object;

    (void)condition;
    length = g_socket_receive_message(socket, NULL, &vector, 1, NULL, NULL, &flags, NULL, &error);
    if (length < 0 && g_error_matches(error, G_IO_ERROR, G_IO_ERROR_WOULD_BLOCK))
        return G_SOURCE_CONTINUE;
    if (length <= 0) {
        disconnect_client(self, G_IO_ERROR_CONNECTION_CLOSED, "Route executor disconnected", TRUE);
        return G_SOURCE_REMOVE;
    }
    if (flags & MSG_TRUNC || !json_parser_load_from_data(parser, packet, length, NULL))
        goto invalid;
    root = json_parser_get_root(parser);
    if (!root || !JSON_NODE_HOLDS_OBJECT(root))
        goto invalid;
    object = json_node_get_object(root);
    if (json_object_has_member(object, "event")) {
        gint64 serial;
        g_autoptr(CadRouteClient) hold = g_object_ref(self);
        if (json_object_get_size(object) != 2 || !member_type(object, "event", G_TYPE_STRING) ||
            !member_type(object, "serial", G_TYPE_INT64) ||
            !g_str_equal(json_object_get_string_member(object, "event"), "drained") ||
            g_str_equal(self->phase, "unbound"))
            goto invalid;
        serial = json_object_get_int_member(object, "serial");
        if (serial != self->serial && (!self->pending || serial != self->serial - 1))
            goto invalid;
        self->drained = TRUE;
        disconnect_client(self, G_IO_ERROR_CLOSED, "Call audio drained", FALSE);
        g_signal_emit(self, drained_signal, 0);
        return G_SOURCE_REMOVE;
    }
    if (!self->pending || json_object_get_size(object) != 3 ||
        !member_type(object, "serial", G_TYPE_INT64) ||
        !member_type(object, "success", G_TYPE_BOOLEAN) ||
        !member_type(object, "phase", G_TYPE_STRING) ||
        json_object_get_int_member(object, "serial") != self->serial ||
        !json_object_get_boolean_member(object, "success") ||
        g_strcmp0(json_object_get_string_member(object, "phase"), self->expected_phase))
        goto invalid;

    clear_source(&self->timeout_source);
    g_free(self->phase);
    self->phase = g_steal_pointer(&self->expected_phase);
    task = g_steal_pointer(&self->pending);
    released = g_str_equal(self->phase, "closed");
    if (released) {
        self->drained = TRUE;
        cad_route_client_close(self);
    }
    g_task_return_boolean(task, TRUE);
    return released ? G_SOURCE_REMOVE : G_SOURCE_CONTINUE;

invalid:
    disconnect_client(self, G_IO_ERROR_INVALID_DATA, "Unconfirmed route executor reply", TRUE);
    return G_SOURCE_REMOVE;
}

static gboolean request_timeout(gpointer data)
{
    disconnect_client(data, G_IO_ERROR_TIMED_OUT, "Route executor did not acknowledge", TRUE);
    return G_SOURCE_REMOVE;
}

CadRouteClient *cad_route_client_new(const char *path, guint expected_uid, GError **error)
{
    g_autoptr(CadRouteClient) self = g_object_new(CAD_TYPE_ROUTE_CLIENT, NULL);
    g_autoptr(GSocketAddress) address = g_unix_socket_address_new(path);
    g_autoptr(GCredentials) credentials = NULL;
    g_autoptr(GError) credential_error = NULL;
    uid_t uid;

    self->socket = g_socket_new(G_SOCKET_FAMILY_UNIX, G_SOCKET_TYPE_SEQPACKET,
                                G_SOCKET_PROTOCOL_DEFAULT, error);
    if (!self->socket)
        return NULL;
    g_socket_set_blocking(self->socket, FALSE);
    /* A local connect normally completes immediately. A full listen backlog
     * is an unavailable executor, never authority to queue another owner.
     */
    if (!g_socket_connect(self->socket, address, NULL, error))
        return NULL;
    credentials = g_socket_get_credentials(self->socket, error);
    if (!credentials)
        return NULL;
    uid = g_credentials_get_unix_user(credentials, &credential_error);
    if (credential_error || uid != expected_uid) {
        g_set_error_literal(error, G_IO_ERROR, G_IO_ERROR_PERMISSION_DENIED,
                            "Unexpected route executor owner");
        return NULL;
    }
    self->read_source = g_socket_create_source(self->socket, G_IO_IN | G_IO_HUP | G_IO_ERR, NULL);
    g_source_set_callback(self->read_source, G_SOURCE_FUNC(receive_packet), self, NULL);
    g_source_attach(self->read_source, g_main_context_get_thread_default());
    return g_steal_pointer(&self);
}

static const char *expected_phase(CadRouteClient *self, const char *operation)
{
    if (g_str_equal(operation, "bind"))
        return g_str_equal(self->phase, "unbound") ? "phone" : NULL;
    if (g_str_equal(self->phase, "unbound") || g_str_equal(self->phase, "closed"))
        return NULL;
    if (g_str_equal(operation, "quiesce"))
        return "quiesced";
    if (g_str_equal(operation, "release"))
        return "closed";
    if (g_str_equal(operation, "prepare"))
        return g_str_equal(self->phase, "quiesced") ? "headset" : NULL;
    if (g_str_equal(operation, "restore"))
        return g_str_equal(self->phase, "quiesced") ? "phone" : NULL;
    if (g_str_equal(operation, "mute") &&
        (g_str_equal(self->phase, "phone") || g_str_equal(self->phase, "headset")))
        return self->phase;
    return NULL;
}

void cad_route_client_request(CadRouteClient *self, const char *operation, GVariant *parameters,
                              GAsyncReadyCallback callback, gpointer user_data)
{
    g_autoptr(GTask) task = g_task_new(self, NULL, callback, user_data);
    g_autoptr(JsonBuilder) builder = json_builder_new();
    g_autoptr(JsonGenerator) generator = json_generator_new();
    g_autoptr(JsonNode) root = NULL;
    g_autofree char *packet = NULL;
    g_autoptr(GError) error = NULL;
    const char *phase;
    const char *key;
    GVariant *value;
    GVariantIter iterator;
    gsize length;

    if (!self->socket) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_CLOSED, "Route owner closed");
        return;
    }
    if (self->pending) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_PENDING, "Route operation pending");
        return;
    }
    if (!operation || !(phase = expected_phase(self, operation)) || !parameters ||
        !g_variant_is_of_type(parameters, G_VARIANT_TYPE_VARDICT) || self->serial == G_MAXINT64) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                "Invalid route request");
        return;
    }
    json_builder_begin_object(builder);
    json_builder_set_member_name(builder, "serial");
    json_builder_add_int_value(builder, self->serial + 1);
    json_builder_set_member_name(builder, "operation");
    json_builder_add_string_value(builder, operation);
    g_variant_iter_init(&iterator, parameters);
    while (g_variant_iter_next(&iterator, "{&sv}", &key, &value)) {
        g_autoptr(GVariant) item = value;
        if (g_str_equal(key, "serial") || g_str_equal(key, "operation") ||
            (!g_variant_is_of_type(item, G_VARIANT_TYPE_STRING) &&
             !g_variant_is_of_type(item, G_VARIANT_TYPE_BOOLEAN))) {
            g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                    "Invalid route field");
            return;
        }
        json_builder_set_member_name(builder, key);
        if (g_variant_is_of_type(item, G_VARIANT_TYPE_STRING))
            json_builder_add_string_value(builder, g_variant_get_string(item, NULL));
        else
            json_builder_add_boolean_value(builder, g_variant_get_boolean(item));
    }
    json_builder_end_object(builder);
    root = json_builder_get_root(builder);
    json_generator_set_root(generator, root);
    packet = json_generator_to_data(generator, &length);
    if (length > 2048) {
        g_task_return_new_error(task, G_IO_ERROR, G_IO_ERROR_INVALID_ARGUMENT,
                                "Oversized route request");
        return;
    }
    ++self->serial;
    self->expected_phase = g_strdup(phase);
    self->pending = g_steal_pointer(&task);
    if (g_socket_send(self->socket, packet, length, NULL, &error) != (gssize)length) {
        /* A terminated call can already have queued its authenticated drain
         * receipt and closed the peer. Consume that packet before discarding
         * the socket; a failed write alone still proves no cleanup.
         * Signal handlers can release the final external client reference.
         */
        g_autoptr(CadRouteClient) hold = g_object_ref(self);
        receive_packet(self->socket, G_IO_IN, self);
        if (self->socket)
            disconnect_client(self, G_IO_ERROR_CONNECTION_CLOSED, "Route request did not send",
                              TRUE);
        return;
    }
    self->timeout_source = g_timeout_source_new_seconds(30);
    g_source_set_callback(self->timeout_source, request_timeout, self, NULL);
    g_source_attach(self->timeout_source, g_task_get_context(self->pending));
}

gboolean cad_route_client_request_finish(CadRouteClient *self, GAsyncResult *result, GError **error)
{
    g_return_val_if_fail(g_task_is_valid(result, self), FALSE);
    return g_task_propagate_boolean(G_TASK(result), error);
}

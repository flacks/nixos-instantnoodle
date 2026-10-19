/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <mm-errors-types.h>
#include "mm-loc-engine-lock.h"
#include "mm-modem-helpers-qmi.h"

/* LOC engine lock transactions */
/* LOC lock commands have both a QMI response and an indication. Subscribe
 * before submitting the command and require both to succeed, in either order. */


typedef struct {
    LocEngineLock lock;
    gboolean      response_received;
    gboolean      indication_received;
    gboolean      completed;
    gulong        indication_id;
    guint         timeout_id;
    GError       *error;
} LocEngineLockContext;

static void
loc_engine_lock_context_free (LocEngineLockContext *ctx)
{
    g_assert (!ctx->indication_id);
    g_assert (!ctx->timeout_id);
    g_clear_error (&ctx->error);
    g_free (ctx);
}

static void
loc_engine_lock_complete (GTask *task)
{
    LocEngineLockContext *ctx = g_task_get_task_data (task);

    if (ctx->completed)
        return;
    ctx->completed = TRUE;
    if (ctx->indication_id) {
        g_signal_handler_disconnect (g_task_get_source_object (task), ctx->indication_id);
        ctx->indication_id = 0;
    }
    if (ctx->timeout_id) {
        g_source_remove (ctx->timeout_id);
        ctx->timeout_id = 0;
    }
    if (ctx->error)
        g_task_return_error (task, g_steal_pointer (&ctx->error));
    else {
        LocEngineLock *lock = g_new (LocEngineLock, 1);

        *lock = ctx->lock;
        g_task_return_pointer (task, lock, g_free);
    }
    /* The initial reference belongs to the signal/timeout pair. The QMI
     * response has its own reference and may arrive after a timeout. */
    g_object_unref (task);
}

static gboolean
loc_engine_lock_timeout (GTask *task)
{
    LocEngineLockContext *ctx = g_task_get_task_data (task);

    ctx->timeout_id = 0;
    if (!ctx->error)
        g_set_error_literal (&ctx->error, MM_CORE_ERROR, MM_CORE_ERROR_ABORTED,
                             "Timed out waiting for LOC engine lock completion");
    loc_engine_lock_complete (task);
    return G_SOURCE_REMOVE;
}

static void
loc_engine_lock_indication_received (GTask *task, GError *error)
{
    LocEngineLockContext *ctx = g_task_get_task_data (task);

    ctx->indication_received = TRUE;
    ctx->error = error;
    /* Ignore duplicate indications while waiting for the response. */
    g_signal_handler_disconnect (g_task_get_source_object (task), ctx->indication_id);
    ctx->indication_id = 0;
    if (ctx->response_received)
        loc_engine_lock_complete (task);
}

static void
loc_engine_lock_get_indication (QmiClientLoc                        *client,
                                QmiIndicationLocGetEngineLockOutput *output,
                                GTask                               *task)
{
    LocEngineLockContext  *ctx = g_task_get_task_data (task);
    QmiLocIndicationStatus status;
    QmiLocLockType         legacy;
    GError                *error = NULL;

    if (!qmi_indication_loc_get_engine_lock_output_get_indication_status (output, &status, &error) ||
        !mm_error_from_qmi_loc_indication_status (status, &error)) {
        loc_engine_lock_indication_received (task, error);
        return;
    }
    ctx->lock.extended = qmi_indication_loc_get_engine_lock_output_get_lock_clients (
        output, &ctx->lock.clients, &error);
    if (!ctx->lock.extended) {
        /* Only absence permits the legacy fallback. A malformed modern field
         * must not silently reduce a 64-bit policy to the legacy two bits. */
        if (!g_error_matches (error, QMI_CORE_ERROR, QMI_CORE_ERROR_TLV_NOT_FOUND)) {
            loc_engine_lock_indication_received (task, error);
            return;
        }
        g_clear_error (&error);
        if (!qmi_indication_loc_get_engine_lock_output_get_lock_type (output, &legacy, &error)) {
            loc_engine_lock_indication_received (task, error);
            return;
        }
        switch (legacy) {
        case QMI_LOC_LOCK_TYPE_NONE: ctx->lock.clients = 0; break;
        case QMI_LOC_LOCK_TYPE_MI:   ctx->lock.clients = QMI_LOC_LOCK_CLIENT_AFW; break;
        case QMI_LOC_LOCK_TYPE_MT:   ctx->lock.clients = QMI_LOC_LOCK_CLIENT_NFW; break;
        case QMI_LOC_LOCK_TYPE_ALL:  ctx->lock.clients = QMI_LOC_LOCK_CLIENT_AFW | QMI_LOC_LOCK_CLIENT_NFW; break;
        default:
            g_set_error (&error, MM_CORE_ERROR, MM_CORE_ERROR_FAILED,
                         "Unknown legacy LOC engine lock: %u", legacy);
            break;
        }
    }
    loc_engine_lock_indication_received (task, error);
}

static void
loc_engine_lock_set_indication (QmiClientLoc                        *client,
                                QmiIndicationLocSetEngineLockOutput *output,
                                GTask                               *task)
{
    QmiLocIndicationStatus status;
    GError                *error = NULL;

    if (qmi_indication_loc_set_engine_lock_output_get_indication_status (output, &status, &error))
        mm_error_from_qmi_loc_indication_status (status, &error);
    loc_engine_lock_indication_received (task, error);
}

static void
loc_engine_lock_response_received (GTask *task, GError *error)
{
    LocEngineLockContext *ctx = g_task_get_task_data (task);

    if (ctx->completed) {
        g_clear_error (&error);
        g_object_unref (task);
        return;
    }
    ctx->response_received = TRUE;
    if (error) {
        g_clear_error (&ctx->error);
        ctx->error = error;
        loc_engine_lock_complete (task);
    } else if (ctx->indication_received)
        loc_engine_lock_complete (task);
    g_object_unref (task);
}

static void
loc_engine_lock_get_ready (QmiClientLoc *client, GAsyncResult *res, GTask *task)
{
    QmiMessageLocGetEngineLockOutput *output;
    GError *error = NULL;

    output = qmi_client_loc_get_engine_lock_finish (client, res, &error);
    if (output) {
        qmi_message_loc_get_engine_lock_output_get_result (output, &error);
        qmi_message_loc_get_engine_lock_output_unref (output);
    }
    loc_engine_lock_response_received (task, error);
}

static void
loc_engine_lock_set_ready (QmiClientLoc *client, GAsyncResult *res, GTask *task)
{
    QmiMessageLocSetEngineLockOutput *output;
    GError *error = NULL;

    output = qmi_client_loc_set_engine_lock_finish (client, res, &error);
    if (output) {
        qmi_message_loc_set_engine_lock_output_get_result (output, &error);
        qmi_message_loc_set_engine_lock_output_unref (output);
    }
    loc_engine_lock_response_received (task, error);
}

LocEngineLock *
loc_engine_lock_finish (QmiClientLoc *client, GAsyncResult *res, GError **error)
{
    return g_task_propagate_pointer (G_TASK (res), error);
}

static GTask *
loc_engine_lock_task_new (QmiClientLoc *client, gboolean set,
                          GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = g_task_new (client, NULL, callback, user_data);
    LocEngineLockContext *ctx = g_new0 (LocEngineLockContext, 1);

    g_task_set_task_data (task, ctx, (GDestroyNotify) loc_engine_lock_context_free);
    ctx->indication_id = g_signal_connect (
        client, set ? "set-engine-lock" : "get-engine-lock",
        set ? G_CALLBACK (loc_engine_lock_set_indication) : G_CALLBACK (loc_engine_lock_get_indication), task);
    /* Bound the whole transaction, including a missing indication. The QMI
     * response timeout is shorter so normal timeout completion drains it. */
    ctx->timeout_id = g_timeout_add_seconds (6, (GSourceFunc) loc_engine_lock_timeout, task);
    return task;
}

void
loc_engine_lock_get (QmiClientLoc *client, GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = loc_engine_lock_task_new (client, FALSE, callback, user_data);

    qmi_client_loc_get_engine_lock (client, NULL, 5, NULL,
                                    (GAsyncReadyCallback) loc_engine_lock_get_ready, g_object_ref (task));
}

void
loc_engine_lock_set (QmiClientLoc *client, const LocEngineLock *lock,
                     GAsyncReadyCallback callback, gpointer user_data)
{
    QmiMessageLocSetEngineLockInput *input;
    QmiLocLockType legacy;
    GTask *task = loc_engine_lock_task_new (client, TRUE, callback, user_data);
    LocEngineLockContext *ctx = g_task_get_task_data (task);

    ctx->lock = *lock;
    if (!lock->extended && (lock->clients & ~(guint64) (QMI_LOC_LOCK_CLIENT_AFW | QMI_LOC_LOCK_CLIENT_NFW))) {
        g_set_error_literal (&ctx->error, MM_CORE_ERROR, MM_CORE_ERROR_FAILED,
                             "LOC legacy engine lock cannot represent this client mask");
        loc_engine_lock_complete (task);
        return;
    }
    switch (lock->clients & (QMI_LOC_LOCK_CLIENT_AFW | QMI_LOC_LOCK_CLIENT_NFW)) {
    case 0: legacy = QMI_LOC_LOCK_TYPE_NONE; break;
    case QMI_LOC_LOCK_CLIENT_AFW: legacy = QMI_LOC_LOCK_TYPE_MI; break;
    case QMI_LOC_LOCK_CLIENT_NFW: legacy = QMI_LOC_LOCK_TYPE_MT; break;
    default: legacy = QMI_LOC_LOCK_TYPE_ALL; break;
    }
    input = qmi_message_loc_set_engine_lock_input_new ();
    qmi_message_loc_set_engine_lock_input_set_lock_type (input, legacy, NULL);
    /* SDX55 acknowledges the modern AFW unlock without applying it. Prefer
     * the legacy encoding when it represents the entire mask; otherwise keep
     * the full modern value. Both paths still require modern-mask readback. */
    if (lock->clients & ~(guint64) (QMI_LOC_LOCK_CLIENT_AFW | QMI_LOC_LOCK_CLIENT_NFW))
        qmi_message_loc_set_engine_lock_input_set_lock_clients (input, lock->clients, NULL);
    qmi_client_loc_set_engine_lock (client, input, 5, NULL,
                                    (GAsyncReadyCallback) loc_engine_lock_set_ready, g_object_ref (task));
    qmi_message_loc_set_engine_lock_input_unref (input);
}
/* End LOC engine lock transactions */

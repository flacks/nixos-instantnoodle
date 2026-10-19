/* SPDX-License-Identifier: GPL-2.0-or-later */
#include <mm-errors-types.h>
#include "mm-loc-policy-restore.h"
#include <ModemManager.h>

/* LOC restore-only policy */
typedef struct {
    MMLocPolicyLease *lease;
    gchar           *nonce;
    gboolean         verifying;
    gboolean         query_uncertain;
} LocRestoreContext;

static void
loc_restore_context_free (LocRestoreContext *ctx)
{
    g_free (ctx->nonce);
    g_free (ctx);
}

gboolean
loc_policy_restore_finish (QmiClientLoc *client, GAsyncResult *res,
                           gboolean *query_uncertain, GError **error)
{
    LocRestoreContext *ctx = g_task_get_task_data (G_TASK (res));

    if (query_uncertain)
        *query_uncertain = ctx->query_uncertain;
    return g_task_propagate_boolean (G_TASK (res), error);
}

static void loc_restore_read_ready (QmiClientLoc *client, GAsyncResult *res, GTask *task);

static void
loc_restore_written (QmiClientLoc *client, GAsyncResult *res, GTask *task)
{
    GError *error = NULL;
    LocEngineLock *lock = loc_engine_lock_finish (client, res, &error);

    if (!lock) {
        g_task_return_error (task, error);
        g_object_unref (task);
        return;
    }
    g_free (lock);
    loc_engine_lock_get (client, (GAsyncReadyCallback) loc_restore_read_ready, task);
}

static void
loc_restore_read_ready (QmiClientLoc *client, GAsyncResult *res, GTask *task)
{
    LocRestoreContext *ctx = g_task_get_task_data (task);
    GError *error = NULL;
    LocEngineLock *lock = loc_engine_lock_finish (client, res, &error);

    if (!lock) {
        ctx->query_uncertain = TRUE;
        g_task_return_error (task, error);
    } else if (!lock->extended) {
        g_task_return_new_error (task, MM_CORE_ERROR, MM_CORE_ERROR_FAILED,
                                 "AFW restoration requires the complete LOC client lock mask");
    } else if (lock->clients & QMI_LOC_LOCK_CLIENT_AFW) {
        if (!mm_loc_policy_lease_retire (ctx->lease, ctx->nonce, &error))
            g_task_return_error (task, error);
        else
            g_task_return_boolean (task, TRUE);
    } else if (ctx->verifying) {
        g_task_return_new_error (task, MM_CORE_ERROR, MM_CORE_ERROR_FAILED,
                                 "LOC restoration readback did not confirm AFW locked");
    } else {
        ctx->verifying = TRUE;
        lock->clients |= QMI_LOC_LOCK_CLIENT_AFW;
        loc_engine_lock_set (client, lock, (GAsyncReadyCallback) loc_restore_written, task);
        g_free (lock);
        return;
    }
    g_free (lock);
    g_object_unref (task);
}

void
loc_policy_restore (QmiClientLoc *client, MMLocPolicyLease *lease,
                     GAsyncReadyCallback callback, gpointer user_data)
{
    GTask *task = g_task_new (client, NULL, callback, user_data);
    LocRestoreContext *ctx = g_new0 (LocRestoreContext, 1);

    ctx->lease = lease;
    ctx->nonce = g_strdup (mm_loc_policy_lease_get_nonce (lease));
    g_task_set_task_data (task, ctx, (GDestroyNotify) loc_restore_context_free);
    if (!ctx->nonce) {
        g_task_return_boolean (task, TRUE);
        g_object_unref (task);
        return;
    }
    loc_engine_lock_get (client, (GAsyncReadyCallback) loc_restore_read_ready, task);
}
/* End LOC restore-only policy */

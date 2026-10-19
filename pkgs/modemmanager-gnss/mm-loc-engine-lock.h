/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MM_LOC_ENGINE_LOCK_H
#define MM_LOC_ENGINE_LOCK_H

#include <libqmi-glib.h>

typedef struct {
    guint64  clients;
    gboolean extended;
} LocEngineLock;

void loc_engine_lock_get (QmiClientLoc *client, GAsyncReadyCallback callback, gpointer user_data);
void loc_engine_lock_set (QmiClientLoc *client, const LocEngineLock *lock,
                          GAsyncReadyCallback callback, gpointer user_data);
LocEngineLock *loc_engine_lock_finish (QmiClientLoc *client, GAsyncResult *res, GError **error);

#endif

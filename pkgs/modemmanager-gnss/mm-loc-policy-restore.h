/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MM_LOC_POLICY_RESTORE_H
#define MM_LOC_POLICY_RESTORE_H

#include "mm-loc-engine-lock.h"
#include "mm-loc-policy-lease.h"

/* Restore only an owned lease; never unlock or start GPS. The caller retains
 * the lease and its per-device lock until completion. A failed query must not
 * be retried on this client because its indication is uncorrelated. */
void loc_policy_restore (QmiClientLoc *client, MMLocPolicyLease *lease,
                         GAsyncReadyCallback callback, gpointer user_data);
gboolean loc_policy_restore_finish (QmiClientLoc *client, GAsyncResult *res,
                                     gboolean *query_uncertain, GError **error);

#endif

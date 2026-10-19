/* SPDX-License-Identifier: GPL-2.0-or-later */
#ifndef MM_LOC_POLICY_LEASE_H
#define MM_LOC_POLICY_LEASE_H

#include <gio/gio.h>

typedef struct _MMLocPolicyLease MMLocPolicyLease;

/* Host machine ID plus QMI equipment ID (IMEI, MEID or ESN), never a SIM or a
 * transient QRTR node. Returns a newly allocated opaque SHA-256 device key. */
gchar *mm_loc_policy_device_key (const gchar *machine_id,
                                 const gchar *equipment_id,
                                 GError     **error);

/* The caller supplies an existing private state directory with trusted parents
 * and a SHA-256 binding to this host and a verified stable equipment identity.
 * Keep the returned device lock for the owner's whole lifetime. All users of
 * this journal must cooperate with that lock; arbitrary external AFW writers
 * cannot be coordinated by a filesystem lease or a non-atomic modem mask API. */
MMLocPolicyLease *mm_loc_policy_lease_open      (const gchar       *directory,
                                               const gchar       *device_key,
                                               GError           **error);
void              mm_loc_policy_lease_free      (MMLocPolicyLease *lease);
const gchar      *mm_loc_policy_lease_get_nonce (MMLocPolicyLease *lease);

/* Success means the intent is atomically published and synced to disk. Do not
 * unlock AFW on failure. A failed directory sync may still leave a pending
 * nonce: preserve and reconcile it, including after object/process loss. */
gboolean mm_loc_policy_lease_begin (MMLocPolicyLease *lease, GError **error);

/* Call only after fresh, complete firmware readback confirms AFW is locked.
 * Pass the nonce saved by that operation, not a later operation's nonce.
 * A failed retirement sync retains the in-memory nonce for a bounded retry. */
gboolean mm_loc_policy_lease_retire (MMLocPolicyLease *lease,
                                    const gchar      *expected_nonce,
                                    GError          **error);

#endif

/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "native-ready.h"

typedef struct {
    guint32 card;
    char *name;
    char *serial;
    char *label;
    char *profile;
    char *previous_profile;
} CadHeadset;

typedef struct _CadHeadsetLease CadHeadsetLease;

/* All operations and lease references belong to the same main context. */

void cad_headset_free(CadHeadset *headset);
CadHeadset *cad_headset_copy(const CadHeadset *headset);

/* Read-only connected BlueZ cards with an available duplex profile. Codec
 * priority belongs to the audio server; no device or codec name is hard-coded.
 * The caller refreshes discovery after card changes and server replacement.
 */
void cad_headset_list_async(pa_context *context, GCancellable *cancel, GAsyncReadyCallback callback,
                            gpointer data);
GPtrArray *cad_headset_list_finish(GAsyncResult *result, GError **error);

CadHeadsetLease *cad_headset_lease_new(pa_context *context, const CadHeadset *headset);
CadHeadsetLease *cad_headset_lease_ref(CadHeadsetLease *lease);
void cad_headset_lease_unref(CadHeadsetLease *lease);
gboolean cad_headset_lease_has_pending_profile(CadHeadsetLease *lease);

/* Caller must inhibit modem TX and drain preceding PCM before preparation.
 * The snapshot pins the card identity, target and previous profile. A failed
 * or cancelled request may already have selected the profile: retain the
 * lease for restoration, and never treat failure as proof of no mutation.
 * The lease pins the audio-server connection and rejects overlapping commands.
 * Lost write acknowledgements leave it uncertain: a readback cannot establish
 * that a pending server-side profile change was cancelled.
 * An acknowledged application must also be observed before restoration can
 * succeed; the old profile may still be visible during that interval.
 * No defaults, stream routing, volumes or microphone mute are changed here.
 */
void cad_headset_prepare_async(CadHeadsetLease *lease, GCancellable *cancel,
                               GAsyncReadyCallback callback, gpointer data);
CadNativeReady *cad_headset_prepare_finish(GAsyncResult *result, GError **error);

/* After confirmed PCM teardown, restore only while this same card still has
 * our selected profile. A newer external selection is preserved, not undone.
 */
void cad_headset_restore_async(CadHeadsetLease *lease, GCancellable *cancel,
                               GAsyncReadyCallback callback, gpointer data);
gboolean cad_headset_restore_finish(GAsyncResult *result, GError **error);

/* Mirror user intent onto the selected Pulse source, after rechecking its
 * PipeWire serial. The modem bridge's separate software mute remains required.
 */
void cad_headset_mute_async(CadHeadsetLease *lease, const CadNativeReady *ready, gboolean muted,
                            GCancellable *cancel, GAsyncReadyCallback callback, gpointer data);
gboolean cad_headset_mute_finish(GAsyncResult *result, GError **error);

/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gtk/gtk.h>

#define CC_TYPE_FINGERPRINT_TARGET (cc_fingerprint_target_get_type ())
G_DECLARE_FINAL_TYPE (CcFingerprintTarget, cc_fingerprint_target, CC, FINGERPRINT_TARGET, GObject)

CcFingerprintTarget *cc_fingerprint_target_new (GtkWindow *parent,
                                                const char *device_name,
                                                GError **error);
void cc_fingerprint_target_prepare (CcFingerprintTarget *self,
                                    GDBusConnection *connection,
                                    GCancellable *cancellable,
                                    GAsyncReadyCallback callback,
                                    gpointer data);
gboolean cc_fingerprint_target_prepare_finish (CcFingerprintTarget *self,
                                               GAsyncResult *result,
                                               GError **error);
void cc_fingerprint_target_set_feedback (CcFingerprintTarget *self,
                                         const char *message,
                                         gboolean accepted);
void cc_fingerprint_target_begin_cleanup (CcFingerprintTarget *self);
void cc_fingerprint_target_close (CcFingerprintTarget *self);

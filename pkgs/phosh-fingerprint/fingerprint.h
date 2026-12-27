/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gtk/gtk.h>

G_BEGIN_DECLS

#define PHOSH_TYPE_FINGERPRINT (phosh_fingerprint_get_type ())
G_DECLARE_FINAL_TYPE (PhoshFingerprint, phosh_fingerprint, PHOSH, FINGERPRINT, GtkButton)

GtkWidget *phosh_fingerprint_new (void);
void     phosh_fingerprint_set_allowed (PhoshFingerprint *self, gboolean allowed);
gboolean phosh_fingerprint_position (PhoshFingerprint *self, int width, int height,
                                     double scale, GtkAllocation *allocation);
void     phosh_fingerprint_set_paging (PhoshFingerprint *self, gboolean paging);
void     phosh_fingerprint_attach_hint (PhoshFingerprint *self, GtkWidget *hint);
void     phosh_fingerprint_attach_mask (PhoshFingerprint *self, GtkOverlay *overlay);
void     phosh_fingerprint_cancel (PhoshFingerprint *self);

G_END_DECLS

/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gio/gio.h>
#include <pulse/pulseaudio.h>

#define CAD_TYPE_MEDIA_POLICY (cad_media_policy_get_type())
G_DECLARE_FINAL_TYPE(CadMediaPolicy, cad_media_policy, CAD, MEDIA_POLICY, GObject)

/* One audio-server connection owns this policy. Default-device observations
 * are read-only until a call starts. The "changed" signal reports new user
 * output selection; endpoint/profile transactions remain the route owner's.
 */
CadMediaPolicy *cad_media_policy_new(pa_context *context);
void cad_media_policy_refresh(CadMediaPolicy *self);
void cad_media_policy_begin(CadMediaPolicy *self);
void cad_media_policy_end_async(CadMediaPolicy *self, GAsyncReadyCallback callback, gpointer data);
guint32 cad_media_policy_get_card(CadMediaPolicy *self);
gboolean cad_media_policy_get_speaker(CadMediaPolicy *self);
void cad_media_policy_route_async(CadMediaPolicy *self, guint32 sink, guint32 source,
                                  GAsyncReadyCallback callback, gpointer data);
gboolean cad_media_policy_route_finish(CadMediaPolicy *self, GAsyncResult *result, GError **error);

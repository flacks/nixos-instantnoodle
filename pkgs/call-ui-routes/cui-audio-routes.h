/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once

#include <gio/gio.h>
#include <libcallaudio.h>

#define CUI_TYPE_AUDIO_ROUTES (cui_audio_routes_get_type ())
G_DECLARE_FINAL_TYPE (CuiAudioRoutes, cui_audio_routes, CUI, AUDIO_ROUTES,
                      GObject)

CuiAudioRoutes *cui_audio_routes_new (void);
void        cui_audio_routes_set_active (CuiAudioRoutes *self, gboolean active);
GMenuModel *cui_audio_routes_get_menu (CuiAudioRoutes *self);
GActionGroup *cui_audio_routes_get_actions (CuiAudioRoutes *self);
gboolean      cui_audio_routes_get_managed (CuiAudioRoutes *self);
gboolean      cui_audio_routes_get_pending (CuiAudioRoutes *self);
gboolean      cui_audio_routes_get_ready (CuiAudioRoutes *self);
gboolean      cui_audio_routes_get_failed (CuiAudioRoutes *self);
const char   *cui_audio_routes_get_selected (CuiAudioRoutes *self);
const char   *cui_audio_routes_get_label (CuiAudioRoutes *self);
CallAudioMicState cui_audio_routes_get_mic_state (CuiAudioRoutes *self);
gboolean cui_audio_routes_get_mic_ready (CuiAudioRoutes *self);
gboolean cui_audio_routes_get_mic_pending (CuiAudioRoutes *self);
gboolean cui_audio_routes_get_mic_failed (CuiAudioRoutes *self);
void cui_audio_routes_mute (CuiAudioRoutes *self, gboolean muted);

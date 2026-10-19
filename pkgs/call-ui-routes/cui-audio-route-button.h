/* SPDX-License-Identifier: LGPL-2.1-or-later */
#pragma once

#include <gtk/gtk.h>
#include "cui-audio-routes.h"

void cui_audio_route_button_attach (CuiAudioRoutes  *routes,
                                    GtkToggleButton *speaker);
void cui_audio_mute_button_attach (CuiAudioRoutes *routes,
                                   GtkToggleButton *button);

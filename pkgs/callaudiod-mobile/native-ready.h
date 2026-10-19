/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gio/gio.h>
#include <pulse/pulseaudio.h>

typedef struct {
    guint32 sink;
    guint32 source;
    char *sink_name;
    char *source_name;
    pa_proplist *sink_properties;
    pa_proplist *source_properties;
    gboolean muted;
} CadNativeReady;

/* Main-context-only observation of a single duplex card profile. Does not
 * change ports, defaults, levels or mute. Cancellation and context loss fail
 * the observation; callers must also reject superseded route generations.
 */
void cad_native_ready_async(pa_context *context, guint32 card, const char *profile,
                            GCancellable *cancel, GAsyncReadyCallback callback, gpointer data);
/* Mode selection may overlap Speaker selection. Follow the active profile
 * within this exact UCM verb, pinning it across each complete observation.
 */
void cad_native_ready_mode_async(pa_context *context, guint32 card, const char *verb,
                                 GCancellable *cancel, GAsyncReadyCallback callback, gpointer data);
CadNativeReady *cad_native_ready_finish(GAsyncResult *result, GError **error);
void cad_native_ready_free(CadNativeReady *ready);

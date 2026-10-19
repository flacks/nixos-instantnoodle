/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <gio/gio.h>

G_BEGIN_DECLS

#define CAD_TYPE_ROUTE_CLIENT (cad_route_client_get_type())
G_DECLARE_FINAL_TYPE(CadRouteClient, cad_route_client, CAD, ROUTE_CLIENT, GObject)

/* CallAudio owns this connection for a real modem call, not a dialer window.
 * Use this object only from its creating main context. A closed connection is
 * not evidence that remote PCM has drained. There is
 * deliberately no reconnect method: the controller must qualify cleanup first.
 */
CadRouteClient *cad_route_client_new(const char *path, guint expected_uid, GError **error);
void cad_route_client_close(CadRouteClient *self);
/* True only after an explicit clean release reply or asynchronous drained event.
 * The "drained" signal accompanies unsolicited cleanup (for example hangup).
 * A lost connection alone never sets this flag.
 */
gboolean cad_route_client_is_drained(CadRouteClient *self);

/* Exactly one outstanding command. Completion always runs from the main loop,
 * after packet resources have been released, never inline. Parameters use a{sv}.
 * The operation and expected phase are validated before sending. No samples,
 * destinations or credentials belong in this protocol. A queued success may
 * precede a later lost signal; validate the controller's epoch/action before
 * publishing it. A lost signal invalidates pending policy even if an earlier
 * request already completed at the transport boundary.
 */
void cad_route_client_request(CadRouteClient *self, const char *operation, GVariant *parameters,
                              GAsyncReadyCallback callback, gpointer user_data);
gboolean cad_route_client_request_finish(CadRouteClient *self, GAsyncResult *result,
                                         GError **error);

G_END_DECLS

/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include "cad-operation.h"
#include "call-watch.h"
#include "route-controller.h"

#define CAD_TYPE_ROUTE_OWNER (cad_route_owner_get_type())
G_DECLARE_FINAL_TYPE(CadRouteOwner, cad_route_owner, CAD, ROUTE_OWNER, GObject)

/* The manager owns this object; the watcher and executor connection outlive
 * individual dialer windows. The manager observes "changed" for publication.
 */
CadRouteOwner *cad_route_owner_new(CadCallWatch *watch, const char *socket_path, guint server_uid);
gboolean cad_route_owner_handle(CadRouteOwner *self, CadOperation *operation);
void cad_route_owner_native_changed(CadRouteOwner *self);
gboolean cad_route_owner_is_engaged(CadRouteOwner *self);
CadRoute cad_route_owner_get_route(CadRouteOwner *self);
gboolean cad_route_owner_get_muted(CadRouteOwner *self);
void cad_route_owner_refresh_headsets(CadRouteOwner *self);
void cad_route_owner_endpoint_removed(CadRouteOwner *self, gboolean source, guint32 index);
guint32 cad_route_owner_get_source(CadRouteOwner *self);
/* Route IDs are earpiece, speaker or bluetooth:<server object serial>.
 * Capabilities and confirmed selection share this owner across all UIs. */
GVariant *cad_route_owner_get_routes(CadRouteOwner *self);
char *cad_route_owner_get_route_id(CadRouteOwner *self);
void cad_route_owner_select_async(CadRouteOwner *self, const char *route,
                                  GAsyncReadyCallback callback, gpointer data);
gboolean cad_route_owner_select_finish(CadRouteOwner *self, GAsyncResult *result, GError **error);
/* Capture BEFORE querying the native source. A NULL token means that source
 * cannot currently express intent. Completion always consumes the token.
 */
gpointer cad_route_owner_observe_begin(CadRouteOwner *self, guint32 source);
void cad_route_owner_observe_end(gpointer token, guint32 source, gboolean muted);

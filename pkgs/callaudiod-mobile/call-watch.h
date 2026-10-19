/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once
#include <gio/gio.h>

#define CAD_TYPE_CALL_WATCH (cad_call_watch_get_type())
G_DECLARE_FINAL_TYPE(CadCallWatch, cad_call_watch, CAD, CALL_WATCH, GObject)

/* Read-only ModemManager observation. The changed signal invalidates previous
 * snapshots. Only one active call is eligible; the executor still independently
 * checks its actual call and runtime before accepting a binding.
 */
CadCallWatch *cad_call_watch_new(GDBusConnection *connection);
const char *cad_call_watch_get_path(CadCallWatch *self);
/* Intent only: a sole listed call, including dialing/ringing/held or unresolved
 * state. This never authorizes PCM. Zero serial means removed/terminated; each
 * new list entry has a fresh serial even when an owner reuses an object path. */
const char *cad_call_watch_get_live_path(CadCallWatch *self);
guint64 cad_call_watch_get_call_serial(CadCallWatch *self, const char *path);
const char *cad_call_watch_get_owner(CadCallWatch *self);
guint64 cad_call_watch_get_epoch(CadCallWatch *self);
/* False while any listed call has unresolved state, or the owner is absent. */
gboolean cad_call_watch_is_ready(CadCallWatch *self);

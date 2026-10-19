/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    CAD_ROUTE_UNKNOWN,
    CAD_ROUTE_EARPIECE,
    CAD_ROUTE_SPEAKER,
    CAD_ROUTE_BLUETOOTH,
} CadRoute;

typedef enum {
    CAD_ROUTE_QUIESCE,
    CAD_ROUTE_PREPARE,
    CAD_ROUTE_APPLY_MUTE,
    CAD_ROUTE_RELEASE,
} CadRouteActionKind;

typedef struct {
    uint64_t serial;
    CadRouteActionKind kind;
    CadRoute route;
    bool muted;
} CadRouteAction;

typedef struct {
    uint64_t epoch;
    uint64_t serial;
    uint64_t revision;
    uint64_t query;
} CadRouteObservation;

/* Single-main-context controller. Executors must not call next() again until
 * their completed callback has unwound and released its operation resources.
 * Quiesce acknowledges closed paired PCM and a closed transmit gate; prepare
 * acknowledges the requested route AND its replacement source/link readiness.
 */
typedef struct {
    CadRoute route;
    bool muted;
    uint64_t epoch;
    uint64_t serial;
    uint64_t revision;
    uint64_t query;
    CadRoute requested;
    CadRoute prepared;
    CadRoute phone_route;
    CadRouteAction pending;
    bool in_flight;
    bool quiesced;
    bool mute_dirty;
    bool failed;
    bool ending;
    bool must_drain;
} CadRouteController;

void cad_route_init(CadRouteController *self);
/* Adopt a confirmed native route for a newly established call. */
bool cad_route_begin(CadRouteController *self, uint64_t epoch,
                     CadRoute route, bool muted);
/* After a positively drained executor session, rebind the still-active call
 * and reapply its last phone route under a fresh transmit hold. */
bool cad_route_begin_recovery(CadRouteController *self, uint64_t epoch, CadRoute route, bool muted);
bool cad_route_select(CadRouteController *self, CadRoute route,
                      bool bluetooth_available);
bool cad_route_set_muted(CadRouteController *self, bool muted);
/* Capture before issuing a source query, not when its reply arrives. The
 * adapter additionally verifies that the reply belongs to its selected source.
 */
bool cad_route_observation_begin(CadRouteController *self,
                                 CadRouteObservation *observation);
bool cad_route_observe_muted(CadRouteController *self,
                             const CadRouteObservation *observation, bool muted);
bool cad_route_next(CadRouteController *self, CadRouteAction *action);
bool cad_route_complete(CadRouteController *self, uint64_t serial, bool success);
/* Stop accepting call requests, drain outstanding work, then release media. */
void cad_route_end(CadRouteController *self);
void cad_route_headset_lost(CadRouteController *self);
void cad_route_disconnect(CadRouteController *self);
/* Only the executor's verified drain/requalification permits this reset.
 * A new Pulse connection or backend process is not proof of DSP cleanup.
 */
bool cad_route_reset_drained(CadRouteController *self);

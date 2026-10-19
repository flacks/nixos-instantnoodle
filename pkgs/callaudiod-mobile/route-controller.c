/* SPDX-License-Identifier: GPL-3.0-or-later */
#include "route-controller.h"

#include <string.h>

void cad_route_init(CadRouteController *self)
{
    memset(self, 0, sizeof(*self));
}

bool cad_route_begin(CadRouteController *self, uint64_t epoch,
                     CadRoute route, bool muted)
{
    if (!epoch || self->epoch || self->in_flight || self->failed ||
        (route != CAD_ROUTE_EARPIECE && route != CAD_ROUTE_SPEAKER))
        return false;

    self->epoch = epoch;
    ++self->revision;
    self->route = self->requested = self->prepared = route;
    self->phone_route = route;
    self->muted = muted;
    return true;
}

bool cad_route_begin_recovery(CadRouteController *self, uint64_t epoch, CadRoute route, bool muted)
{
    if (!cad_route_begin(self, epoch, route, muted))
        return false;
    self->route = CAD_ROUTE_UNKNOWN;
    self->must_drain = true;
    return true;
}

bool cad_route_select(CadRouteController *self, CadRoute route,
                      bool bluetooth_available)
{
    if (!self->epoch || self->failed || self->ending ||
        (route != CAD_ROUTE_EARPIECE && route != CAD_ROUTE_SPEAKER &&
         route != CAD_ROUTE_BLUETOOTH) ||
        (route == CAD_ROUTE_BLUETOOTH && !bluetooth_available))
        return false;

    self->requested = route;
    ++self->revision;
    return true;
}

bool cad_route_set_muted(CadRouteController *self, bool muted)
{
    if (!self->epoch || self->failed || self->ending)
        return false;

    if (self->muted != muted) {
        self->muted = muted;
        self->mute_dirty = true;
    }
    ++self->revision;
    return true;
}

static bool observation_ready(const CadRouteController *self)
{
    return self->epoch && !self->failed && !self->ending && !self->in_flight &&
        !self->must_drain && !self->quiesced && !self->mute_dirty &&
        self->route == self->requested;
}

bool cad_route_observation_begin(CadRouteController *self,
                                 CadRouteObservation *observation)
{
    if (!observation_ready(self))
        return false;
    *observation = (CadRouteObservation) {
        .epoch = self->epoch,
        .serial = self->serial,
        .revision = self->revision,
        .query = ++self->query,
    };
    return true;
}

bool cad_route_observe_muted(CadRouteController *self,
                             const CadRouteObservation *observation, bool muted)
{
    if (!observation_ready(self) || observation->epoch != self->epoch ||
        observation->serial != self->serial ||
        observation->revision != self->revision ||
        observation->query != self->query)
        return false;

    /* Stable-source changes can be GNOME Sound intent. Requests and newer
     * reads supersede outstanding queries, including idempotent requests.
     */
    return cad_route_set_muted(self, muted);
}

bool cad_route_next(CadRouteController *self, CadRouteAction *action)
{
    CadRouteActionKind kind;

    if (!self->epoch || self->failed || self->in_flight)
        return false;

    if (self->must_drain) {
        kind = CAD_ROUTE_QUIESCE;
    } else if (self->ending) {
        kind = self->quiesced && self->prepared == CAD_ROUTE_UNKNOWN
            ? CAD_ROUTE_RELEASE : CAD_ROUTE_QUIESCE;
    } else if (self->route != self->requested || self->quiesced) {
        if (!self->quiesced || (self->prepared != CAD_ROUTE_UNKNOWN &&
                               self->prepared != self->requested))
            kind = CAD_ROUTE_QUIESCE;
        else if (self->prepared != self->requested)
            kind = CAD_ROUTE_PREPARE;
        else
            kind = CAD_ROUTE_APPLY_MUTE;
    } else if (self->mute_dirty) {
        kind = CAD_ROUTE_APPLY_MUTE;
    } else {
        return false;
    }

    self->pending = (CadRouteAction) {
        .serial = ++self->serial,
        .kind = kind,
        .route = self->requested,
        .muted = self->muted,
    };
    self->in_flight = true;
    if (kind == CAD_ROUTE_QUIESCE)
        self->route = CAD_ROUTE_UNKNOWN;
    *action = self->pending;
    return true;
}

bool cad_route_complete(CadRouteController *self, uint64_t serial, bool success)
{
    if (!self->in_flight || serial != self->pending.serial)
        return false;

    self->in_flight = false;
    if (!success) {
        self->failed = true;
        self->route = CAD_ROUTE_UNKNOWN;
        return true;
    }

    switch (self->pending.kind) {
    case CAD_ROUTE_QUIESCE:
        self->must_drain = false;
        self->quiesced = true;
        self->prepared = CAD_ROUTE_UNKNOWN;
        break;
    case CAD_ROUTE_PREPARE:
        self->prepared = self->pending.route;
        break;
    case CAD_ROUTE_APPLY_MUTE:
        self->mute_dirty = self->pending.muted != self->muted;
        if (!self->ending && !self->must_drain && !self->mute_dirty &&
            self->prepared == self->requested) {
            self->route = self->prepared;
            self->quiesced = false;
            if (self->route != CAD_ROUTE_BLUETOOTH)
                self->phone_route = self->route;
        }
        break;
    case CAD_ROUTE_RELEASE:
        self->epoch = 0;
        self->ending = self->quiesced = self->mute_dirty = false;
        break;
    default:
        return false;
    }
    return true;
}

void cad_route_end(CadRouteController *self)
{
    if (self->epoch) {
        self->ending = true;
        self->route = self->requested = CAD_ROUTE_UNKNOWN;
    }
}

void cad_route_headset_lost(CadRouteController *self)
{
    if (!self->epoch || self->failed || self->ending)
        return;

    if (self->route == CAD_ROUTE_BLUETOOTH ||
        self->prepared == CAD_ROUTE_BLUETOOTH ||
        self->requested == CAD_ROUTE_BLUETOOTH ||
        (self->in_flight && self->pending.kind == CAD_ROUTE_PREPARE &&
         self->pending.route == CAD_ROUTE_BLUETOOTH)) {
        self->route = CAD_ROUTE_UNKNOWN;
        self->must_drain = true;
        ++self->revision;
        if (self->requested == CAD_ROUTE_BLUETOOTH)
            self->requested = self->phone_route;
    }
}

void cad_route_disconnect(CadRouteController *self)
{
    self->failed = true;
    self->in_flight = false;
    self->route = CAD_ROUTE_UNKNOWN;
}

bool cad_route_reset_drained(CadRouteController *self)
{
    uint64_t serial = self->serial;
    uint64_t revision = self->revision;
    uint64_t query = self->query;

    if (self->in_flight || (self->epoch && !self->failed))
        return false;
    cad_route_init(self);
    /* Never recycle a ticket while delayed executor replies may exist. */
    self->serial = serial;
    self->revision = revision;
    self->query = query;
    return true;
}

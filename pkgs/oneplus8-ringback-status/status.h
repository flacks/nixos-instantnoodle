/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <libqmi-glib.h>

/* VOICE All Call Status (0x002e). TLV 0x01 has a count and seven
 * bytes per call. A second call is unambiguous only beside one held
 * leg. Never use its alert source to decide who should play the tone. */
static const char *select_outgoing(const guint8 *calls, guint16 n,
                                   const guint8 **target_out, const guint8 **held_out)
{
    const guint8 *target, *held = NULL;

    if (!calls || n < 1 || n != 1 + 7 * calls[0])
        return "invalid";
    if (!calls[0])
        return "idle";
    if (calls[0] > 2)
        return "ignored";
    target = calls + 1;
    if (calls[0] == 2) {
        held = target + 7;
        if (target[0] == held[0])
            return "invalid";
        if (target[1] == QMI_VOICE_CALL_STATE_HOLD) {
            held = target;
            target += 7;
        }
        if (held[1] != QMI_VOICE_CALL_STATE_HOLD || target[1] == QMI_VOICE_CALL_STATE_HOLD)
            return "ignored";
    }
    if (target[3] != QMI_VOICE_CALL_DIRECTION_MO)
        return "ignored";

    *target_out = target;
    *held_out = held;
    return NULL;
}

/* Match an optional VOICE call attribute array to the same outgoing call.
 * Every entry is a call ID and a fixed-width little-endian value. */
static const char *attribute(const guint8 *attrs, guint16 len, guint width,
                             const guint8 *target, const guint8 *held, guint8 *value)
{
    const guint8 *entry = NULL;

    if (!attrs || (len == 1 && !attrs[0]))
        return "missing";
    if (!len || attrs[0] > (held ? 2 : 1) || len != 1 + (1 + width) * attrs[0])
        return "invalid";
    if (attrs[0] == 2 && attrs[1] == attrs[2 + width])
        return "invalid";
    for (guint i = 0; i < attrs[0]; i++) {
        const guint8 *item = attrs + 1 + (1 + width) * i;
        if (held && item[0] == held[0])
            continue;
        if (item[0] != target[0])
            return "invalid";
        entry = item;
    }
    if (!entry)
        return "missing";
    /* Only small enumerated values are defined here. Never truncate. */
    for (guint i = 2; i <= width; i++)
        if (entry[i])
            return "unknown";
    *value = entry[1];
    return NULL;
}

static const char *media_state(const guint8 *calls, guint16 n, const guint8 *attrs,
                               guint16 len, gboolean quality)
{
    const guint8 *target, *held;
    const char *problem = select_outgoing(calls, n, &target, &held);
    const char *const direction[] = {"none", "tx", "rx", "both"};
    const char *const state[] = {"ok", "retry", "paused", "unready"};
    guint8 value;

    if (problem)
        return problem;
    problem = attribute(attrs, len, quality ? 4 : 8, target, held, &value);
    if (problem)
        return problem;
    if (value > 3)
        return "unknown";
    return quality ? state[value] : direction[value];
}

static const char *status(const guint8 *calls, guint16 n, const guint8 *alerts, guint16 len)
{
    const guint8 *target, *held;
    const char *problem = select_outgoing(calls, n, &target, &held);
    guint8 type;

    if (problem)
        return problem;
    switch (target[1]) {
    case QMI_VOICE_CALL_STATE_ORIGINATION:
    case QMI_VOICE_CALL_STATE_CC_IN_PROGRESS:
        return "dialing";
    case QMI_VOICE_CALL_STATE_CONVERSATION:
        return "active";
    case QMI_VOICE_CALL_STATE_DISCONNECTING:
    case QMI_VOICE_CALL_STATE_END:
        return "ended";
    case QMI_VOICE_CALL_STATE_ALERTING:
        problem = attribute(alerts, len, 1, target, held, &type);
        if (problem)
            return !strcmp(problem, "missing") ? "ringing source=missing" : "ringing source=invalid";
        switch (type) {
        case 0: return "ringing source=network";
        case 1: return "ringing source=phone";
        default: return "ringing source=unknown";
        }
    default:
        return "ignored";
    }
}

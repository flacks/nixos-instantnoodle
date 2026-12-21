/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <libqmi-glib.h>

/* VOICE All Call Status (0x002e). TLV 0x01 has a count and seven
 * bytes per call. A second call is unambiguous only beside one held
 * leg. Never use its alert source to decide who should play the tone. */
static const char *status(const guint8 *calls, guint16 n, const guint8 *alerts, guint16 len)
{
    const guint8 *target, *held = NULL, *source = NULL;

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
        if (!alerts || (len == 1 && !alerts[0]))
            return "ringing source=missing";
        /* TLV 0x12 has one (id, source) pair per reported alert.
         * Reports can omit the held call and the arrays need not align. */
        if (!len || alerts[0] > calls[0] || len != 1 + 2 * alerts[0])
            return "ringing source=invalid";
        if (alerts[0] == 2 && alerts[1] == alerts[3])
            return "ringing source=invalid";
        for (guint i = 0; i < alerts[0]; i++) {
            const guint8 *attr = alerts + 1 + 2 * i;
            if (held && attr[0] == held[0])
                continue;
            if (attr[0] != target[0])
                return "ringing source=invalid";
            source = attr;
        }
        if (!source)
            return "ringing source=missing";
        switch (source[1]) {
        case 0: return "ringing source=network";
        case 1: return "ringing source=phone";
        default: return "ringing source=unknown";
        }
    default:
        return "ignored";
    }
}

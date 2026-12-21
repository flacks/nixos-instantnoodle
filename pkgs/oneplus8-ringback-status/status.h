/* SPDX-License-Identifier: GPL-2.0-or-later */
#pragma once
#include <libqmi-glib.h>

/* VOICE All Call Status (0x002e). libqmi 1.38 does not decode the
 * optional alerting array (0x12). Never infer the source from state alone.
 * The indication contains a count and seven bytes per call in TLV 0x01.
 * Ignore simultaneous calls to avoid attributing a tone to the wrong leg. */
static const char *status(const guint8 *calls, guint16 n, const guint8 *alerts, guint16 len)
{
    if (!calls || n < 1 || n != 1 + 7 * calls[0])
        return "invalid";
    if (!calls[0])
        return "idle";
    if (calls[0] != 1 || calls[4] != QMI_VOICE_CALL_DIRECTION_MO)
        return "ignored";

    switch (calls[2]) {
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
        if (len != 3 || alerts[0] != 1 || alerts[1] != calls[1])
            return "ringing source=invalid";
        /* Same values as QmiVoiceAlertingType in libqmi 1.40. */
        switch (alerts[2]) {
        case 0: return "ringing source=network";
        case 1: return "ringing source=phone";
        default: return "ringing source=unknown";
        }
    default:
        return "ignored";
    }
}

# SPDX-License-Identifier: GPL-2.0-or-later
"""Decode the stock Semco IMX586 table; no correction or EEPROM writes."""

LSC_POINTS = 221
LSC_POINTS_PER_PAGE = 51
LSC_PHYSICAL_SIZE = 1109


def decode_lsc(raw: bytes) -> list[list[int]]:
    """Return R/Gr/Gb/B values, retaining Android's page-padding rule.

    Stock camera.qcom.so FormatLSCData adds one to all eight byte offsets
    before points 51, 102, 153 and 204. A page contains 51 five-byte
    coefficients and one unused byte; the table spans 1109 physical bytes.
    These raw values are not yet qualified shading-correction gains.
    """
    if len(raw) != LSC_PHYSICAL_SIZE:
        raise ValueError("Semco lens shading needs all 1109 physical bytes")
    result = []
    for point in range(LSC_POINTS):
        offset = point * 5 + point // LSC_POINTS_PER_PAGE
        result.append(
            [
                (((raw[offset + 4] >> (6 - 2 * channel)) & 3) << 8)
                | raw[offset + channel]
                for channel in range(4)
            ]
        )
    return result

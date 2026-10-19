# SPDX-License-Identifier: GPL-2.0-or-later
"""Stock-qualified LSC40 calibration arithmetic, without mode/ISP policy."""

import math
import struct

from factory import LSC_POINTS


def _f32(value):
    return struct.unpack("<f", struct.pack("<f", value))[0]


def calibrate_lsc40(ambient, golden, measured):
    """Return four float planes in R/Gr/Gb/B order, with equal green planes.

    The owned stock routine first divides the golden reference by the handset
    measurements, multiplies each plane by its ambient tuning gain, then averages
    Gr and Gb. Preserve its float32 operation order. This does not select a stock
    tuning branch, resample a sensor mode, or apply hardware Q10 packing/clamps.
    """
    converted = []
    for planes in (ambient, golden, measured):
        if len(planes) != 4 or any(len(plane) != LSC_POINTS for plane in planes):
            raise ValueError("LSC40 requires four planes of 221 coefficients")
        try:
            rounded = [[_f32(value) for value in plane] for plane in planes]
        except (OverflowError, struct.error) as error:
            raise ValueError(
                "LSC40 coefficients must be representable as float32"
            ) from error
        if not all(
            math.isfinite(value) and value > 0 for plane in rounded for value in plane
        ):
            raise ValueError(
                "LSC40 calibration coefficients must be finite and positive"
            )
        converted.append(rounded)
    ambient, golden, measured = converted
    if not all(
        1 <= value <= 1023 and value.is_integer()
        for plane in measured
        for value in plane
    ):
        raise ValueError("Factory measurements must be nonzero decoded 10-bit integers")
    result = []
    for gain, reference, sample in zip(ambient, golden, measured):
        result.append(
            [_f32(g * _f32(r / s)) for g, r, s in zip(gain, reference, sample)]
        )
    green = [_f32(_f32(gr + gb) * 0.5) for gr, gb in zip(result[1], result[2])]
    result[1] = green
    result[2] = green.copy()
    return result

# SPDX-License-Identifier: GPL-2.0-or-later
"""Generate a development software-ISP profile from explicitly selected LSC40 data."""

import argparse
import json
from pathlib import Path

from factory import LSC_POINTS, decode_lsc
from shading import calibrate_lsc40


def software_profile(tuning, factory_raw):
    """Return the bounded RGB mesh accepted by libcamera's Lsc algorithm.

    This retains the caller's module/branch choice. It does not claim that
    Android selected that branch, reproduce its padded hardware grid, or infer
    lens shading from the colors of an unmeasured calibration board.
    """
    if (
        tuning.get("planes") != ["R", "Gr", "Gb", "B"]
        or tuning.get("points_per_plane") != LSC_POINTS
    ):
        raise ValueError("Expected the qualified four-plane LSC40 layout")
    chain = tuning.get("chain", [])
    if not chain or chain[0].get("symbol") != "lsc40_ife":
        raise ValueError("Select an LSC40 IFE module and branch explicitly")
    golden_rows = tuning["golden"]["rows"]
    ambient_rows = tuning["ambient"]["rows"]
    if len(golden_rows) != 1 or not 1 <= len(ambient_rows) <= 32:
        raise ValueError("Expected one reference and a bounded ambient region list")
    golden = golden_rows[0]
    points = decode_lsc(factory_raw)
    measured = [[point[channel] for point in points] for channel in range(4)]
    regions = []
    for row in ambient_rows:
        low, high = row["low"], row["high"]
        if (
            not isinstance(low, (float, int))
            or not isinstance(high, (float, int))
            or not 1 <= low <= high <= 100000
            or int(low) != low
            or int(high) != high
            or (regions and low <= regions[-1]["high"])
            or not golden["low"] <= low <= high <= golden["high"]
        ):
            raise ValueError("Invalid, overlapping or unreferenced CCT region")
        corrected = calibrate_lsc40(row["planes"], golden["planes"], measured)
        # The stock-qualified calibration has already merged Gr and Gb.
        gains = [corrected[c][point] for point in range(LSC_POINTS) for c in (0, 1, 3)]
        if any(not 0 < gain <= 16 for gain in gains):
            raise ValueError(
                "Correction exceeds the software ISP's supported gain range"
            )
        regions.append({"low": int(low), "high": int(high), "gains": gains})
    return {"width": 17, "height": 13, "regions": regions}


def camera_tuning(base, profile):
    """Add shading without replacing the sensor's other algorithms or calibration."""
    import yaml

    result = yaml.safe_load(base)
    if not isinstance(result, dict) or result.get("version") != 1:
        raise ValueError("Expected a version 1 software ISP tuning document")
    algorithms = result.get("algorithms")
    if not isinstance(algorithms, list) or any(
        not isinstance(algorithm, dict) or len(algorithm) != 1
        for algorithm in algorithms
    ):
        raise ValueError("Expected a software ISP algorithm list")
    if any("Lsc" in algorithm for algorithm in algorithms):
        raise ValueError("Refusing to add a second lens-shading algorithm")
    algorithms.append({"Lsc": profile})
    return result


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "tuning", type=Path, help="Explicitly decoded module/branch JSON"
    )
    parser.add_argument("factory", type=Path, help="Saved handset calibration JSON")
    parser.add_argument(
        "--base", type=Path, help="Existing sensor tuning, including lens calibration"
    )
    args = parser.parse_args()
    selected = json.loads(args.tuning.read_text())
    factory = json.loads(args.factory.read_text())
    profile = software_profile(selected, bytes.fromhex(factory["lsc"]))
    result = (
        camera_tuning(args.base.read_text(), profile) if args.base else {"Lsc": profile}
    )
    # JSON is valid YAML and preserves the complete float values deterministically.
    print(json.dumps(result, indent=2, allow_nan=False))

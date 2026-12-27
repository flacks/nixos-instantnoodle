# SPDX-License-Identifier: MIT
"""Compare processed flat fields from two camera-quality-statistics runs."""

import argparse
import json
import sys
from pathlib import Path

WIDTH, HEIGHT = 3992, 3000
ROWS, COLS = 8, 12


def unique_fields(pairs):
    fields = dict(pairs)
    if len(fields) != len(pairs):
        raise ValueError("duplicate JSON field")
    return fields


def samples(index, length, divisions):
    # statistics.c starts a new four-pixel stride at every tile boundary.
    extent = (index + 1) * length // divisions - index * length // divisions
    return (extent + 3) // 4


def read_grid(path):
    if not path.is_file():
        raise ValueError("expected a regular statistics file")
    with path.open("rb") as stream:
        data = stream.read(65537)
    if len(data) > 65536:
        raise ValueError("oversized statistics file")
    obj = json.loads(data.decode("utf-8"), object_pairs_hook=unique_fields)
    if (
        not isinstance(obj, dict)
        or obj.keys() != {"width", "height", "tiles"}
        or type(obj["width"]) is not int
        or obj["width"] != WIDTH
        or type(obj["height"]) is not int
        or obj["height"] != HEIGHT
        or not isinstance(obj["tiles"], list)
        or len(obj["tiles"]) != ROWS * COLS
    ):
        raise ValueError("expected a full-size 12 by 8 grid")
    grid = {}
    for tile in obj["tiles"]:
        keys = {"row", "col", "count", "clipped_fraction", "rgb", "unclipped_rgb"}
        if not isinstance(tile, dict) or tile.keys() != keys:
            raise ValueError("invalid tile fields")
        row, col = tile["row"], tile["col"]
        if (
            type(row) is not int
            or not 0 <= row < ROWS
            or type(col) is not int
            or not 0 <= col < COLS
            or (row, col) in grid
            or type(tile["count"]) is not int
            or tile["count"] != samples(row, HEIGHT, ROWS) * samples(col, WIDTH, COLS)
        ):
            raise ValueError("invalid tile position or sample count")
        fraction = tile["clipped_fraction"]
        if type(fraction) not in (int, float) or fraction != 0:
            raise ValueError("clipped or invalid samples")
        for rgb in (tile["rgb"], tile["unclipped_rgb"]):
            if (
                not isinstance(rgb, list)
                or len(rgb) != 3
                or any(type(v) not in (int, float) or not 32 <= v <= 249 for v in rgb)
            ):
                raise ValueError("dark or invalid channel")
        if tile["rgb"] != tile["unclipped_rgb"]:
            raise ValueError("inconsistent unclipped means")
        grid[row, col] = tile["rgb"]
    return grid


def summarize(grid, channel):
    def mean(rows, cols):
        return sum(grid[r, c][channel] for r in rows for c in cols) / (
            len(rows) * len(cols)
        )

    center = mean((3, 4), (5, 6))
    corners = {
        "top_left": mean((0, 1), (0, 1)),
        "top_right": mean((0, 1), (10, 11)),
        "bottom_left": mean((6, 7), (0, 1)),
        "bottom_right": mean((6, 7), (10, 11)),
        "left_minus_right": mean(range(ROWS), (0, 1)) - mean(range(ROWS), (10, 11)),
        "top_minus_bottom": mean((0, 1), range(COLS)) - mean((6, 7), range(COLS)),
    }
    return center, {key: 100 * value / center for key, value in corners.items()}


def compare(reference, candidate):
    result = {}
    for i, channel in enumerate("RGB"):
        a, before = summarize(reference, i)
        b, after = summarize(candidate, i)
        if 10 * max(a, b) > 11 * min(a, b):
            raise ValueError("center channel means differ by over 10 percent")
        result[channel] = {
            "center": {"reference": a, "candidate": b},
            "reference_pct": {k: round(v, 3) for k, v in before.items()},
            "candidate_pct": {k: round(v, 3) for k, v in after.items()},
            "delta_pp": {k: round(after[k] - v, 3) for k, v in before.items()},
        }
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--matched-setup",
        action="store_true",
        required=True,
        help="confirm matched camera, field, light, geometry and exposure",
    )
    parser.add_argument("reference", type=Path)
    parser.add_argument("candidate", type=Path)
    args = parser.parse_args()
    try:
        if args.reference.samefile(args.candidate):
            raise ValueError("need two independent captures")
        result = compare(read_grid(args.reference), read_grid(args.candidate))
    except (OSError, RecursionError, UnicodeError, json.JSONDecodeError):
        print("Cannot read statistics JSON", file=sys.stderr)
        return 1
    except ValueError as exc:
        print(f"Comparison refused ({exc})", file=sys.stderr)
        return 1
    print(json.dumps(result, indent=2, allow_nan=False))
    return 0


if __name__ == "__main__":
    sys.exit(main())
